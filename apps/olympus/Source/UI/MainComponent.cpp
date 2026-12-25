// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#include "MainComponent.h"
#include "../Export.h"
#include "../Mcp.h"

namespace olympus::gui
{
namespace
{
const char* const kAudioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg;*.caf";
const char* const kImportWildcard = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.m4a;*.ogg;*.caf;*.mid;*.midi";

// The master fader's tooltip: its current value, so the fader can be read without the mouse on the scale.
juce::String masterTooltip (double db)
{
    const juce::String value = db <= -100.0 ? juce::String ("-inf") : (db >= 0.0 ? "+" : "") + juce::String (db, 1);
    return "Master gain " + value + " dB (double-click for 0 dB)";
}
constexpr int kMargin = 16, kHeaderHeight = 116, kRowC = 80; // kRowC: the top bar's third row (the device, the position)
constexpr int kMonitorTop = kHeaderHeight + 2, kMonitorHeight = 28; // the MONITOR strip, under the header
constexpr int kBodyTop = kMonitorTop + kMonitorHeight + 8;
// the ticks the position text counts in (a display unit, not the tempo map's kTicksPerBeat)
constexpr int kDisplayTicksPerBeat = 960;

juce::String timeText (juce::int64 sample, double rate)
{
    const double s = rate > 0.0 ? (double) sample / rate : 0.0;
    const int minutes = (int) (s / 60.0);
    return juce::String (minutes).paddedLeft ('0', 2) + ":" + juce::String (std::fmod (s, 60.0), 2).paddedLeft ('0', 5);
}

// True when the device's output array has at least one non-null channel pointer.
bool hasValidOutputChannel (float* const* channels, int numChannels)
{
    if (channels == nullptr || numChannels <= 0)
        return false;
    for (int ch = 0; ch < numChannels; ++ch)
        if (channels[ch] != nullptr)
            return true;
    return false;
}

// Safely clears [startOffset, startOffset + numSamples) across all non-null channels of `buffer`.
void clearOutputRange (juce::AudioBuffer<float>& buffer, int startOffset, int numSamples)
{
    if (numSamples <= 0)
        return;
    const int numOut = buffer.getNumChannels();
    for (int ch = 0; ch < numOut; ++ch)
        if (auto* dst = buffer.getWritePointer (ch))
            juce::FloatVectorOperations::clear (dst + startOffset, numSamples);
}

// Routes a stereo chunk to an output buffer with arbitrary channel count (mono sum, stereo copy,
// or stereo copy + clear extra channels for 5.1/7.1/HDMI) while tolerating sparse null channel pointers.
void copyStereoToOutput (const juce::AudioSourceChannelInfo& info, int destOffset,
                         const juce::AudioBuffer<float>& stereo, int numSamples)
{
    if (info.buffer == nullptr || numSamples <= 0)
        return;
    const int numOut = info.buffer->getNumChannels();
    if (numOut <= 0)
        return;
    const float* srcL = stereo.getReadPointer (0);
    const float* srcR = stereo.getNumChannels() > 1 ? stereo.getReadPointer (1) : srcL;
    if (numOut == 1)
    {
        if (auto* dst = info.buffer->getWritePointer (0))
        {
            float* d = dst + destOffset;
            for (int i = 0; i < numSamples; ++i)
                d[i] = 0.5f * (srcL[i] + srcR[i]);
        }
        return;
    }
    if (auto* dstL = info.buffer->getWritePointer (0))
        juce::FloatVectorOperations::copy (dstL + destOffset, srcL, numSamples);
    if (auto* dstR = info.buffer->getWritePointer (1))
        juce::FloatVectorOperations::copy (dstR + destOffset, srcR, numSamples);
    for (int ch = 2; ch < numOut; ++ch)
        if (auto* dst = info.buffer->getWritePointer (ch))
            juce::FloatVectorOperations::clear (dst + destOffset, numSamples);
}

// "5.2.480  00:09.50": bar, beat and tick of the position (from the tempo map), then the time.
juce::String positionText (const Session& s, juce::int64 sample)
{
    const auto bb = s.tempo.barBeatAt ((double) sample);
    const int ticks = juce::jlimit (0, kDisplayTicksPerBeat - 1, (int) std::floor (bb.fraction * kDisplayTicksPerBeat + 1.0e-9));
    return juce::String (bb.bar) + "." + juce::String (bb.beat) + "." + juce::String (ticks).paddedLeft ('0', 3) + "  "
           + timeText (sample, s.sampleRate > 0.0 ? s.sampleRate : 48000.0);
}

// The tempo as the field shows it: a whole number without decimals, else one decimal.
juce::String bpmText (double bpm)
{
    if (std::abs (bpm - std::round (bpm)) < 0.05) return juce::String ((int) std::round (bpm));
    return juce::String (bpm, 1);
}

// The strip's read-out (the chain's latency) and the '+' button, from the strip's right end: the CORRECTION switch takes the last 176 px.
juce::Rectangle<int> monitorLatencyArea (juce::Rectangle<int> strip) { return { strip.getRight() - 176 - 8 - 120, strip.getY(), 120, strip.getHeight() }; }
int monitorPlusX (juce::Rectangle<int> strip) { return monitorLatencyArea (strip).getX() - 8 - 28; }

// Suffix shown on a slot item when its wet/dry blend is not 100% wet.
juce::String slotWetSuffix (float wet)
{
    if (wet >= 0.999f)
        return {};
    return "  (" + juce::String (juce::roundToInt (wet * 100.0f)) + "% wet)";
}

juce::juce_wchar lowerCase (juce::juce_wchar c) { return (c >= 'A' && c <= 'Z') ? c + ('a' - 'A') : c; }

// The tempo field's look: a glass display, deep pink figures, the bezel's brown round it.
void styleField (juce::TextEditor& field)
{
    field.setFont (ui::lcdFont (14.0f));
    field.setJustification (juce::Justification::centred);
    field.setColour (juce::TextEditor::backgroundColourId, colours::glass);
    field.setColour (juce::TextEditor::textColourId, colours::highlight);
    field.setColour (juce::TextEditor::outlineColourId, colours::brown);
    field.setColour (juce::TextEditor::focusedOutlineColourId, colours::highlight);
    field.setColour (juce::TextEditor::highlightColourId, colours::highlight.withAlpha (0.35f));
    field.setColour (juce::TextEditor::highlightedTextColourId, colours::highlight);
    field.setInputRestrictions (6, "0123456789.");
    field.setSelectAllWhenFocused (true);
}
} // namespace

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

// Audio thread. The gain of a pending fade in at `age` frames from its start: 0 for the `delay` frames the lines hold, then linear over
// kDeclickSamples (frame k of the ramp has gain k / kDeclickSamples), then 1.
static float fadeInGain (int age, int delay)
{
    const int k = age - delay;
    if (k < 0)
        return 0.0f;
    if (k >= transport::kDeclickSamples)
        return 1.0f;
    return (float) k / (float) transport::kDeclickSamples;
}

// Audio thread. A start or a locate begins a fade in. The latency is read now, from the copy syncTransport keeps (0 when there is none).
void MainComponent::Source::beginFade()
{
    fadeDelay = juce::jmax (0, declickLatency.load());
    fadeAge = 0;
    fading = true;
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
            pos = span.start;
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
        fading = false;   // a halt has no tail, and nothing it cut off fades in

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
                Session::addMetronomeWith (chunk, countInTotal - clickLeft + at, countInMap, true);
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
        done += got;
        rolledTo = pos;   // what was rendered: a seek that lands from here on is a jump for the next block
        if (ended)
        {
            playing.store (false);   // the end of the audio stops the transport (no fade: the audio is over)
            state = transport::State::Stopped;
            fading = false;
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

// ---- the window --------------------------------------------------------------------------------------------------------------
MainComponent::MainComponent() : MainComponent (Options {}) {}

MainComponent::MainComponent (Options options) : opts (options)
{
    setLookAndFeel (&look);
    setWantsKeyboardFocus (true);
    session.addFileKeeper ({ this, "in a saved snapshot", [this] (std::set<juce::String>& paths) { snapshotStore.collectFiles (session.projectFile, paths); } });
    settings = Settings::load (opts.settingsFile);
    session.setParallelTracks (settings.parallelTracks);   // the scheduler's workers (Session::setParallelTracks), off unless the file says so
    lastAutosaveMs = juce::Time::getMillisecondCounterHiRes();
    // a pedal the last start left: it died loading the monitor chain or the last project, which are skipped this time (Settings.h)
    monitorSkipped = Settings::takePedal (Settings::monitorPedalFile (opts.settingsFile));
    projectSkipped = Settings::takePedal (Settings::projectPedalFile (opts.settingsFile));

    // The questions. Save / Don't save / Cancel: showYesNoCancelBox returns 1 for the first button, 2 for the second, 0 for the third.
    askUnsaved = [] (const juce::String& message) -> Unsaved
    {
        const int answer = juce::AlertWindow::showYesNoCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Save", "Don't save", "Cancel");
        return answer == 1 ? Unsaved::save : answer == 2 ? Unsaved::discard : Unsaved::cancel;
    };
    chooseSaveFile = [this] (const juce::String& title, const juce::File& start, std::function<void (const juce::File&)> done)
    {
        if (dialogOpen) return;   // one dialog at a time: a second chooser would destroy the one that is open
        dialogOpen = true;
        chooser = std::make_unique<juce::FileChooser> (title, start, "*.olympus");
        chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                              [safe = juce::Component::SafePointer<MainComponent> (this), done] (const juce::FileChooser& fc)
                              {
                                  if (safe == nullptr) return;
                                  safe->dialogOpen = false;
                                  done (fc.getResult());
                              });
    };
    askRecover = [] (const juce::String& message)
    {
        return juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Open it", "Ignore");
    };
    askReload = [] (const juce::String& message)
    {
        return juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Reload", "Keep mine");
    };
    askReplace = [] (const juce::String& message)
    {
        return juce::AlertWindow::showOkCancelBox (juce::MessageBoxIconType::QuestionIcon, "Olympus", message, "Replace", "Cancel");
    };
    notify = [] (const juce::String& message) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::InfoIcon, "Olympus", message); };
    reveal = [] (const juce::File& folder) { folder.revealToUser(); };
    reportError = [] (const juce::String& message) { juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Olympus", message); };
    makeEditorWindow = [this] (const juce::String& title, juce::AudioProcessorEditor* pluginEditor, std::function<void()> closed) -> std::unique_ptr<juce::Component>
    {
        return std::make_unique<PluginWindow> (title, pluginEditor, std::move (closed), true, this);
    };

    // the arrangement reports what the user did; the window owns the transport, the files, the menus and the plugin windows
    arrange.dialogOpen = &dialogOpen;
    arrange.editsHeld = pianoRoll.editsHeld = [this] { return loadingProject || closingTake; };
    editor.runSlow = [this] (const std::function<void()>& job) { runBehindOverlay (job, "Rendering the clip"); };
    editor.onBeforeStructureChange = [this] { closeTrackEditors(); arrange.clearSelection(); };
    arrange.onSeek = [this] (juce::int64 s) { seek (s); };
    arrange.automation = &automation;   // the fader and pan drags tell the writer when the control is held
    mixer.automation = &automation;
    arrange.onStructure = [this] { syncTransport(); updateTitle(); updateTransport(); if (pianoRoll.isVisible()) pianoRoll.refresh(); if (mixer.isVisible()) mixer.refresh(); repaint (noteStrip); };
    arrange.onTrackMenu = [this] (int track) { showTrackMenu (track); };
    arrange.onRemoveTrack = [this] (int track) { removeTrack (track); };
    arrange.onMoveTrack = [this] (int from, int to) { moveTrack (from, to); };
    arrange.onCopyChain = [this] (int from, int to) { copyChain (from, to); };
    arrange.onAddClipEffect = [this] (ClipRef ref)
    {
        const auto pos = getMouseXYRelative();
        const auto anchor = getLocalBounds().contains (pos) ? juce::Rectangle<int> (pos.x, pos.y, 1, 1) : juce::Rectangle<int> (arrange.getX() + 120, arrange.getY() + 40, 1, 1);
        const auto openedAt = session.revision.load (std::memory_order_acquire);
        openPluginPicker (anchor, [safe = juce::Component::SafePointer<MainComponent> (this), ref, openedAt] (const juce::String& plugin)
        {
            if (safe == nullptr) return;
            if (safe->session.revision.load (std::memory_order_acquire) != openedAt) { safe->showError ("The project changed while the list was open: choose the clip again."); return; }
            safe->arrange.addClipEffect (ref, plugin);
        });
    };
    arrange.onDuplicateTrack = [this] (int track) { duplicateTrack (track); };
    arrange.onFilesDropped = [this] (const juce::StringArray& files, int track, juce::int64 at)
    {
        if (! refuseWhileBusy()) importFiles (files, track, at);
    };
    arrange.onProjectDropped = [this] (const juce::File& file) { openProjectRequested (file); };
    arrange.reportError = [this] (const juce::String& message) { showError (message); };
    arrange.onInputMenu = [this] (int track) { showInputMenu (track); };
    arrange.onInstrumentMenu = [this] (int track) { showInstrumentMenu (track); };
    arrange.onLocateMissingAudio = [this] (ClipRef ref) { locateMissingAudio (ref); };
    arrange.onExportMidiClip = [this] (MidiClipRef ref) { if (! refuseWhileBusy()) chooseAndExportMidi (ref.track, ref.clip); };
    arrange.onRescanMissingAudio = [this] { rescanMissingAudio(); };
    arrange.onOpenMidiClip = [this] (MidiClipRef ref)
    {
        if (mixer.isVisible())
        {
            mixer.setVisible (false);
            mixerButton.setToggleState (false, juce::dontSendNotification);
        }
        pianoRoll.setTarget (ref);
        pianoRoll.setVisible (true);
        resized();
        pianoRoll.grabKeyboardFocus();
    };
    // an armed track's meter shows its input: the larger of its one or two device inputs, since the last read
    arrange.inputLevel = [this] (int track)
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked() || session.renderRunning()) return 0.0f;
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size())) return 0.0f;
        const auto& t = *session.tracks[(size_t) track];
        float peak = recorder.inputPeak (t.inputLeft);
        if (t.inputRight >= 0) peak = juce::jmax (peak, recorder.inputPeak (t.inputRight));
        return peak;
    };
    addAndMakeVisible (arrange);

    pianoRoll.onClose = [this]
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    };
    pianoRoll.onStructure = [this]
    {
        syncTransport();
        updateTitle();
        updateTransport();
        arrange.refresh();
        if (mixer.isVisible()) mixer.refresh();
        repaint (noteStrip);
    };
    pianoRoll.reportError = [this] (const juce::String& message) { showError (message); };
    addChildComponent (pianoRoll);

    mixer.onOpenPlugin = [this] (int track, int slot) { openEditor (track, slot); };
    mixer.onAddPlugin = [this] (int track, juce::Rectangle<int> anchor)
    {
        if (session.renderRunning())
        {
            showError ("A render is running: wait for it or cancel it first.");
            return;
        }
        if (session.catalog.names().isEmpty())
        {
            juce::PopupMenu menu;
            menu.addItem ("No plugin found: use PLUGINS", false, false, nullptr);
            menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (mixer.localAreaToGlobal (anchor)));
            return;
        }
        const auto safe = juce::Component::SafePointer<MainComponent> (this);
        openPluginPicker (getLocalArea (&mixer, anchor), [safe, track] (const juce::String& n)
        {
            if (safe == nullptr) return;
            if (safe->session.renderRunning())
            {
                safe->showError ("A render is running: wait for it or cancel it first.");
                return;
            }
            juce::String error;
            bool ok = false;
            if (track == -2)
                ok = safe->editor.addMasterPlugin (n, -1, error);
            else if (juce::isPositiveAndBelow (track, (int) safe->session.tracks.size()))
                ok = safe->editor.addPlugin (track, n, -1, error);
            if (! ok && error.isNotEmpty())
                safe->showError (error);
            safe->requestRefresh();
        });
    };
    mixer.onPluginMenu = [this] (int track, int slot, juce::Rectangle<int> anchor) { showMixerSlotMenu (track, slot, anchor); };
    mixer.onStructure = [this]
    {
        syncTransport();
        updateTitle();
        updateTransport();
        updateMasterFader();
        refreshMasterFxButton();
        arrange.refresh();
        if (pianoRoll.isVisible()) pianoRoll.refresh();
        repaint (noteStrip);
    };
    mixer.reportError = [this] (const juce::String& message) { showError (message); };
    addChildComponent (mixer);

    splitterBar.onDragStart = [this] { dragStartSplitRatio = bodySplitRatio; };
    splitterBar.onDrag = [this] (int deltaY)
    {
        const int avail = juce::jmax (1, bodyArea.getHeight() - 6);
        bodySplitRatio = juce::jlimit (0.20, 0.80, dragStartSplitRatio + (double) deltaY / (double) avail);
        resized();
    };
    addChildComponent (splitterBar);
    addChildComponent (loadingOverlay);

    for (auto* b : { &newButton, &openButton, &libraryButton, &saveButton, &saveAsButton, &addTrackButton, &addMidiButton, &addBusButton, &importButton, &pluginsButton, &renderButton, &exportButton, &audioButton,
                     &rewindButton, &undoButton, &redoButton, &zoomOutButton, &zoomInButton, &zoomFitButton })
        addAndMakeVisible (*b);
    for (auto* b : { &playButton, &recordButton, &loopButton, &metronomeButton, &snapButton, &mixerButton, &punchButton })
    {
        b->setClickingTogglesState (false);   // the session says what state they are in: see updateTransport
        addAndMakeVisible (*b);
    }
    recordButton.lamp = colours::bad;
    punchButton.lamp = colours::bad;      // a punch is a red lamp, as the record is
    addAndMakeVisible (countInButton);
    addAndMakeVisible (guideButton);
    addAndMakeVisible (bpmField);
    addAndMakeVisible (signatureBox);
    addAndMakeVisible (gridBox);
    addAndMakeVisible (deviceLabel);
    deviceLabel.setFont (ui::font (10.5f));
    deviceLabel.setColour (juce::Label::textColourId, colours::dim);
    // the master section: the fader (a drag is one undo step: its Gesture lives from the drag's start to its end), the peak read-out and CLIP
    addAndMakeVisible (masterFader);
    masterFader.setSliderStyle (juce::Slider::LinearHorizontal);
    masterFader.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
    masterFader.setRange (-100.0, 12.0, 0.01);     // -100 is silence (-inf); the Editor clamps the same range
    masterFader.setDoubleClickReturnValue (true, 0.0);
    masterFader.setWantsKeyboardFocus (false);
    masterFader.setTooltip (masterTooltip (0.0));
    masterFader.onDragStart = [this] { masterGesture = std::make_unique<Editor::Gesture> (editor, "Master gain"); };
    masterFader.onDragEnd = [this] { masterGesture.reset(); };
    masterFader.onValueChange = [this]
    {
        editor.setMasterDb ((float) masterFader.getValue());
        masterFader.setTooltip (masterTooltip (masterFader.getValue()));
    };
    addAndMakeVisible (masterPeakLabel);
    masterPeakLabel.setFont (ui::font (10.5f));
    masterPeakLabel.setColour (juce::Label::textColourId, colours::dim);
    masterPeakLabel.setJustificationType (juce::Justification::centred);
    masterPeakLabel.setTooltip ("The master's peak over the last 2 seconds, dBFS, read before the output ceiling of the device.");
    addAndMakeVisible (liveLoudnessLabel);
    liveLoudnessLabel.setFont (ui::font (10.5f));
    liveLoudnessLabel.setColour (juce::Label::textColourId, colours::dim);
    liveLoudnessLabel.setJustificationType (juce::Justification::centred);
    liveLoudnessLabel.setTooltip ("Live loudness of the master: momentary (400 ms), short-term (3 s) and integrated since play started (BS.1770, gated)");
    liveLoudnessLabel.setText ("M -inf  S -inf  I -inf LUFS", juce::dontSendNotification);
    addAndMakeVisible (loudnessButton);
    loudnessButton.setClickingTogglesState (false);
    loudnessButton.setWantsKeyboardFocus (false);
    loudnessButton.setTooltip ("Measure the integrated loudness and true peak of the whole mix (renders it offline; nothing is written to your project)");
    loudnessButton.onClick = [this] { measureLoudness(); };
    addAndMakeVisible (masterClipLamp);
    masterClipLamp.setTooltip ("CLIP: lit once the master reaches 0 dBFS (the device's output is held at full scale). Click to clear it.");
    masterClipLamp.onClick = [this] { clearMasterClip(); };
    addAndMakeVisible (masterFxButton);
    masterFxButton.setClickingTogglesState (false);
    masterFxButton.lamp = colours::highlight;
    masterFxButton.setWantsKeyboardFocus (false);
    masterFxButton.setTooltip ("Master bus FX chain");
    masterFxButton.onClick = [this] { showMasterMenu(); };
    // a focused button would take Space and Return for itself: the keys stay with the window
    for (auto* c : std::initializer_list<juce::Component*> { &newButton, &openButton, &libraryButton, &saveButton, &saveAsButton, &addTrackButton, &addMidiButton, &addBusButton, &importButton, &pluginsButton,
                                                             &renderButton, &exportButton, &audioButton, &rewindButton, &undoButton, &redoButton, &zoomOutButton, &zoomInButton,
                                                             &zoomFitButton, &playButton, &recordButton, &loopButton, &metronomeButton, &snapButton, &mixerButton, &guideButton,
                                                             &signatureBox, &gridBox, &punchButton, &countInButton, &loudnessButton })
        c->setWantsKeyboardFocus (false);

    newButton.onClick = [this] { askToDiscard ("Start a new project and lose them?", [this] { newProject(); }); };
    openButton.onClick = [this] { askToDiscard ("Open another project and lose them?", [this] { chooseAndOpen(); }); };
    libraryButton.onClick = [this] { showLibraryMenu(); };
    saveButton.onClick = [this] { saveProject(); };
    saveAsButton.onClick = [this] { saveProjectAs(); };
    addTrackButton.onClick = [this] { addEmptyTrack(); };
    addMidiButton.onClick = [this] { addMidiTrack(); };
    addBusButton.onClick = [this] { addBusTrack(); };
    importButton.onClick = [this] { chooseAndImport(); };
    pluginsButton.onClick = [this] { showPluginsMenu(); };
    renderButton.onClick = [this] { chooseAndRender(); };
    exportButton.onClick = [this] { chooseAndExport(); };
    audioButton.onClick = [this] { showAudioSettings(); };
    rewindButton.onClick = [this] { rewind(); updateTransport(); };
    playButton.onClick = [this] { togglePlay(); updateTransport(); };
    recordButton.onClick = [this] { toggleRecord(); };
    loopButton.onClick = [this] { toggleLoop(); };
    metronomeButton.onClick = [this] { toggleMetronome(); };
    punchButton.onClick = [this] { togglePunch(); };
    countInButton.onClick = [this] { cycleCountIn(); };
    snapButton.onClick = [this] { if (refusedByRender()) return; editor.setSnap (! session.snapOn); updateTransport(); if (pianoRoll.isVisible()) pianoRoll.refresh(); };
    undoButton.onClick = [this] { undoEdit(); };
    redoButton.onClick = [this] { redoEdit(); };
    zoomOutButton.onClick = [this] { zoomBy (1.0 / 1.5); };
    zoomInButton.onClick = [this] { zoomBy (1.5); };
    zoomFitButton.onClick = [this] { arrange.zoomToFit(); arrange.repaint(); };
    mixerButton.onClick = [this] { toggleMixer(); };

    newButton.setTooltip ("Empty the session.");
    openButton.setTooltip ("Open a saved project (.olympus).");
    libraryButton.setTooltip ("Library: the projects you opened last, templates to start a new project from, and snapshots of this project to come back to.");
    saveButton.setTooltip ("Save the project: the tracks, clips, chains, tempo, markers and loop, and every plugin's settings. Cmd+S.");
    addTrackButton.setTooltip ("Add an empty track.");
    addMidiButton.setTooltip ("Add a MIDI track with the built-in synth.");
    addBusButton.setTooltip ("Add a submix / aux bus track.");
    importButton.setTooltip ("Audio files: each one becomes a track with its clip at the playhead. You can also drop them on the window or a lane.");
    pluginsButton.setTooltip ("Where plugins (VST3, and Audio Units on macOS) are looked for, which were found, and a rescan.");
    renderButton.setTooltip ("Write one WAV per audible track, after its clips, chain, fader and pan, and the mix.");
    exportButton.setTooltip ("Export the final mix (mix.wav) without stems or the monitor chain");
    audioButton.setTooltip ("The audio input and output devices, the sample rate and the buffer size.");
    playButton.setTooltip ("Play from the playhead, or stop (Space). While a take runs, this stops it.");
    recordButton.setTooltip ("Record every armed track from the playhead, with playback. Again stops, and the takes go on their tracks (R).");
    rewindButton.setTooltip ("Back to the loop's start when the loop is on, else to the start (Return).");
    loopButton.setTooltip ("Loop the region between the loop markers (L). A loop with no range yet covers the first four bars.");
    metronomeButton.setTooltip ("A click on every beat, a higher one on the bar. Not in the stems. (Undoable.)");
    punchButton.setTooltip ("Punch: a take is recorded from the punch-in to the punch-out and trimmed to that range at the stop (I sets the punch-in, O the punch-out). Needs layered clips. (Undoable.)");
    countInButton.setTooltip ("Clicks before a take: 0, 1 or 2 bars at the tempo of the record point, the click only; the take starts when they end. Saved with the settings.");
    snapButton.setTooltip ("Snap moves and edges to the grid.");
    undoButton.setTooltip ("Undo the last edit (Cmd+Z).");
    redoButton.setTooltip ("Redo (Shift+Cmd+Z).");
    zoomOutButton.setTooltip ("Zoom out (-).");
    zoomInButton.setTooltip ("Zoom in (+).");
    zoomFitButton.setTooltip ("Zoom so the whole session fits.");
    mixerButton.setTooltip ("Show or hide the console Mixer view.");
    bpmField.setTooltip ("The tempo in beats per minute (20 to 300). Type a number and press Return. Right-click the ruler to change the tempo further on; with tempo changes in the project, this field shows the tempo at the playhead.");
    signatureBox.setTooltip ("The time signature of the project. Right-click the ruler to change it from a later bar on.");
    gridBox.setTooltip ("The grid that snap and the lines of the ruler follow.");

    styleField (bpmField);
    bpmField.onReturnKey = [this] { applyBpm(); grabKeyboardFocus(); };
    bpmField.onFocusLost = [this] { applyBpm(); };

    for (int i = 0; i < signatures.size(); ++i)
        signatureBox.addItem (signatures[i], i + 1);
    signatureBox.setColour (juce::ComboBox::textColourId, colours::highlight);
    signatureBox.onChange = [this]
    {
        const int index = signatureBox.getSelectedItemIndex();
        if (! juce::isPositiveAndBelow (index, signatures.size())) return;
        if (session.renderRunning())
        {
            updateTransport();   // the box shows the project's again
            refusedByRender();
            return;
        }
        const auto parts = juce::StringArray::fromTokens (signatures[index], "/", "");
        editor.setSignature (parts[0].getIntValue(), parts[1].getIntValue());
        updateTransport();
        arrange.repaint();
    };
    for (int g = 0; g <= (int) Grid::ThirtySecond; ++g)
        gridBox.addItem (gridName ((Grid) g), g + 1);
    gridBox.onChange = [this]
    {
        const int index = gridBox.getSelectedItemIndex();
        if (session.renderRunning())
        {
            updateTransport();   // the box shows the project's again
            refusedByRender();
            return;
        }
        if (index >= 0) editor.setGrid ((Grid) index);
        updateTransport();
        arrange.repaint();
        if (pianoRoll.isVisible()) pianoRoll.refresh();
    };

    if (opts.audioDevice)
    {
        // the device the user chose last time, else default output-only (0 inputs, 2 outputs) so macOS does not
        // unconditionally open an input/Bluetooth HFP mic or CoreAudio aggregate device until the user selects inputs in Audio Settings.
        diag.file = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Logs/Olympus/diagnostics.log");
        diag.write ("opening the audio device");   // before the open: a start that hangs in CoreAudio still leaves this line
        auto saved = juce::parseXML (settings.audioDeviceState);
        // A saved setup that pairs an input device with a different output device makes CoreAudio combine two devices at start, and that
        // start can wait on the system's audio server for ever (the window never appears, nothing plays, the Audio test is silent: seen with
        // a USB microphone beside a USB speaker). The output opens alone; the input is chosen again in Audio Settings when a take needs it.
        if (saved != nullptr && saved->getStringAttribute ("audioInputDeviceName").isNotEmpty()
            && saved->getStringAttribute ("audioInputDeviceName") != saved->getStringAttribute ("audioOutputDeviceName"))
        {
            diag.write ("device: saved input '" + saved->getStringAttribute ("audioInputDeviceName") + "' differs from output '"
                        + saved->getStringAttribute ("audioOutputDeviceName") + "': opening the output alone");
            saved->setAttribute ("audioInputDeviceName", "");
        }
        const auto error = deviceManager.initialise (0, 2, saved.get(), true);
        deviceManager.addAudioCallback (&io);
        deviceManager.addChangeListener (this);
        enableMidiInputs();
        deviceManager.addMidiInputDeviceCallback ({}, this);   // the hardware keyboards (handleIncomingMidiMessage)
        if (error.isNotEmpty())
        {
            diag.write ("device error: " + error);
            showError ("The audio device could not be opened: " + error);
        }
        readDevice();
    }
    if (opts.scanPlugins)
    {
        // the last scan is loaded; the folders are read again only when there is none, or when the user asks (PLUGINS > Rescan plugins)
        session.catalog.setUnlicensed (settings.unlicensedPlugins);
        session.catalog.setSuiteOnly (settings.scanSuiteOnly);
        const bool cached = session.catalog.loadCache (Settings::pluginCacheFile (opts.settingsFile));
        if (! cached)
        {
            scanQueued = true;   // the note of an empty scan waits for this scan (notes())
            juce::MessageManager::callAsync ([safe = juce::Component::SafePointer<MainComponent> (this)] { if (safe != nullptr) safe->scanPlugins (false, true); });
        }
    }
    // the checks fill the catalog here, before the monitor chain is read (the app's scan does it above, or after the first scan)
    if (opts.fillCatalog)
        opts.fillCatalog (session.catalog);
    if (! scanQueued)
        loadMonitorChain();
    adoptDeviceRate(); // a session without a rate takes the device's; one with a project at another rate is converted

    addAndMakeVisible (monitorAddButton);
    addAndMakeVisible (monitorBypassButton);
    monitorAddButton.setWantsKeyboardFocus (false);
    monitorBypassButton.setWantsKeyboardFocus (false);
    monitorAddButton.setTooltip ("Add a plugin to the monitor chain, after the others: the headphones hear it. Playback only; not in a render.");
    monitorAddButton.onClick = [this] { showAddMonitorMenu(); };
    monitorBypassButton.setClickingTogglesState (false);
    monitorBypassButton.lamp = colours::good;
    monitorBypassButton.setTooltip ("CORRECTION: the monitor chain is heard. BYPASS: the headphones hear the uncorrected mix. Not saved in the project.");
    monitorBypassButton.onClick = [this] { setMonitorBypassed (! session.monitorBypass); };

    syncTransport();
    updateTransport();
    if (opts.audioDevice)
    {
        diag.file = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Logs/Olympus/diagnostics.log");
        diag.write ("started");
#if JUCE_MAC
        watchdog = std::make_unique<FreezeWatchdog> (diag);
        watchdog->startThread();
#endif
    }
    startTimerHz (30);
}

MainComponent::~MainComponent()
{
    stopTimer();
#if JUCE_MAC
    watchdog.reset();
#endif
    cancelPendingUpdate();
    saveMonitorChain();   // the state of a monitor plugin whose window is still open is kept
    // a take still running keeps its files (Record.h: the takes are never deleted); the project is going away with the window
    if (recorder.isRecording())
        recorder.stop();
    session.midiRecorder.stop();
    session.recording = false;
    if (opts.audioDevice)
    {
        deviceManager.removeMidiInputDeviceCallback ({}, this);
        deviceManager.removeChangeListener (this);
        deviceManager.removeAudioCallback (&io);
    }
    if (pickerBox != nullptr)
    {
        pickerBox->exitModalState (0);
        removeChildComponent (pickerBox);
        pickerBox = nullptr;
    }
    audioDialog.reset();
    closeEditors();
    setLookAndFeel (nullptr);
}

void MainComponent::scanPlugins (bool rescan, bool suiteOnlyScan)
{
    if (scanning) return;
    scanQueued = false;
    scanning = true;
    session.catalog.setSuiteOnly (settings.scanSuiteOnly);
    ScanOptions options;
    options.includeSystem = opts.includeSystemPlugins;
    options.rescan = rescan;
    options.suiteOnly = settings.scanSuiteOnly || suiteOnlyScan;
    options.cacheFile = Settings::pluginCacheFile (opts.settingsFile);
    options.deadMansPedal = Settings::scanPedalFile (opts.settingsFile);
    session.catalog.scan (settings.searchPath(), options);
    session.catalog.saveCache (options.cacheFile);
    scanning = false;
    loadMonitorChain();   // the first scan fills the catalog the chain's plugins are made from
    // a project opened before the scan finished, or a chain read before it: their missing plugins get another try now. Adding one is not an
    // undo step (Editor::clearUndo), and the notes and the strip are read again by refreshNow.
    if (session.retryMissing() > 0)
        editor.clearUndo();
    refreshNow();
}

void MainComponent::updateTitle()
{
    const auto title = windowTitle();
    if (title != shownTitle) { shownTitle = title; if (onTitleChanged) onTitleChanged(); }
}

juce::String MainComponent::windowTitle() const { return "Olympus - " + session.name + (session.dirty ? " *" : ""); }

void MainComponent::showError (const juce::String& message) { if (reportError) reportError (message); }

std::vector<ui::Note> MainComponent::notes() const
{
    AdviceDevice advice;
    advice.running = device.running;
    advice.rate = device.running ? device.rate : 0.0;
    advice.inputs = device.inputs;
    advice.roundTripMs = roundTripMs();
    advice.monitorProblem = monitorProblem;
    advice.monitorSkipped = monitorSkipped && ! monitorLoaded;
    advice.projectSkipped = projectSkipped;
    advice.scanning = scanning || scanQueued;
    monitorLatencyMs();   // refreshes the cache with a try-lock (never waits: notes() runs in paint)
    advice.monitorLatencySamples = monitorLatencyCacheSamples;
    const auto rev = session.revision.load (std::memory_order_acquire);
    const bool suiteOnly = session.catalog.suiteOnly();
    const int catalogCount = session.catalog.names().size();
    const bool cacheValid = cachedNotesRevision != 0
        && rev == cachedNotesRevision
        && advice.running == cachedNotesAdvice.running
        && juce::exactlyEqual (advice.rate, cachedNotesAdvice.rate)
        && advice.inputs == cachedNotesAdvice.inputs
        && juce::exactlyEqual (advice.roundTripMs, cachedNotesAdvice.roundTripMs)
        && advice.monitorProblem == cachedNotesAdvice.monitorProblem
        && advice.monitorSkipped == cachedNotesAdvice.monitorSkipped
        && advice.projectSkipped == cachedNotesAdvice.projectSkipped
        && advice.scanning == cachedNotesAdvice.scanning
        && advice.monitorLatencySamples == cachedNotesAdvice.monitorLatencySamples
        && suiteOnly == cachedNotesSuiteOnly
        && catalogCount == cachedNotesCatalogCount;
    if (isPlaying() && cacheValid && ! notesCache.empty())
        return notesCache;
    const juce::ScopedTryLock sl (session.lock);
    if (sl.isLocked() && ! session.renderRunning())
    {
        notesCache = adviceFor (session, advice);
        cachedNotesRevision = rev;
        cachedNotesAdvice = advice;
        cachedNotesSuiteOnly = suiteOnly;
        cachedNotesCatalogCount = catalogCount;
        return notesCache;
    }
    // The lock is busy or a render runs: what was read with the lock last time, even when that is nothing. adviceFor reads the tracks, the
    // clips and the latencies, so it is never called here without the lock (the same rule as monitorLatencyMs above).
    return notesCache;
}

void MainComponent::askToDiscard (const juce::String& action, std::function<void()> proceed)
{
    // NEW, OPEN and Quit wait while a render runs or another dialog is open (the message thread stays free, and no second chooser replaces one)
    if (refuseWhileBusy()) return;
    // a take that runs is placed first: its clips are what would be lost, and the question then sees them as changes
    if (recorder.isRecording())
        stopRecording();
    if (! session.dirty) { proceed(); return; }
    auto answer = Unsaved::discard;
    {
        const DialogBusy busy (dialogOpen);
        answer = askUnsaved ? askUnsaved ("The project has changes that are not saved. " + action) : Unsaved::discard;
    }
    if (answer == Unsaved::cancel) return;
    // the discarded work's autosave is deleted by the action itself, once that action has gone through (NEW, OPEN, Quit)
    if (answer == Unsaved::discard) { proceed(); return; }
    // Save: a project with a file is written here; one without gets the Save As chooser, and goes on only once its file is written
    if (session.projectFile != juce::File())
    {
        if (saveTo (session.projectFile))
            proceed();
        return;
    }
    // the chooser that asked is still inside its callback: the action (it may open another chooser) runs on the next message
    saveProjectAs ([safe = juce::Component::SafePointer<MainComponent> (this), proceed = std::move (proceed)] (bool saved)
    {
        if (safe == nullptr || ! saved) return;
        juce::MessageManager::callAsync ([safe, proceed]
        {
            // not over a take that is still being written: the action would replace the session the take is placed on
            if (safe != nullptr && ! safe->closingTake) proceed();
        });
    });
}

// ---- the library ----------------------------------------------------------------------------------------------------------------
namespace
{
enum LibraryId { recentBase = 1, templateBase = 100, chooseTemplateFolder = 300, importDawprojectId = 310, clearRecentId = 320, saveSnapshotId = 400, restoreBase = 500, deleteBase = 600 };
}

// Says that the automation of an instrument went with it (UNDO brings both back). Nothing for no lanes.
void MainComponent::tellLanesRemoved (int lanes)
{
    if (lanes > 0 && notify)
        notify (juce::String (lanes) + (lanes == 1 ? " automation lane" : " automation lanes") + " of the instrument before went with it. UNDO brings both back.");
}

juce::PopupMenu MainComponent::buildLibraryMenu()
{
    juce::PopupMenu menu;
    settings.refreshShared (opts.settingsFile);   // the MCP server keeps its projects and the template folder there too
    menu.addSectionHeader ("Recent projects");
    int shown = 0;
    for (int i = 0; i < settings.recentProjects.size(); ++i)
    {
        const juce::File f (settings.recentProjects[i]);
        if (! f.existsAsFile()) continue;
        menu.addItem (recentBase + i, f.getFileNameWithoutExtension() + "   " + f.getParentDirectory().getFileName());
        ++shown;
    }
    if (shown == 0)
        menu.addItem (-1, "(none yet)", false);
    menu.addItem (clearRecentId, "Clear the recent projects", settings.recentProjects.size() > 0);

    menu.addSeparator();
    menu.addSectionHeader ("New from a template");
    const juce::File folder (settings.templateFolder);
    int templates = 0;
    if (settings.templateFolder.isNotEmpty() && folder.isDirectory())
        for (const auto& f : folder.findChildFiles (juce::File::findFiles, false, "*.olympus"))
            if (templates < 90)
                menu.addItem (templateBase + templates++, f.getFileNameWithoutExtension());
    if (templates == 0)
        menu.addItem (-2, settings.templateFolder.isEmpty() ? "(no template folder)" : "(no templates in the folder)", false);
    menu.addItem (chooseTemplateFolder, "Choose the template folder...");

    menu.addSeparator();
    menu.addItem (importDawprojectId, "Import DAWproject session...");

    menu.addSeparator();
    addScenesMenu (menu);

    menu.addSeparator();
    menu.addSectionHeader ("Snapshots of this project");
    menu.addItem (saveSnapshotId, "Save a snapshot...");
    const auto& store = snapshotList();
    juce::PopupMenu restore, remove;
    for (int i = 0; i < store.size() && i < 20; ++i)
    {
        const auto& sn = store.all()[(std::size_t) i];
        const auto label = sn.name + (sn.onDisk ? "" : "  (this run)");
        restore.addItem (restoreBase + i, label);
        remove.addItem (deleteBase + i, label);
    }
    if (store.size() == 0)
    {
        restore.addItem (-3, "(none)", false);
        remove.addItem (-4, "(none)", false);
    }
    if (const int more = store.numNotShown(); more > 0)
        for (auto* m : { &restore, &remove })
            m->addItem (-5, juce::String (more) + " more on disk: delete one to see the next", false);
    menu.addSubMenu ("Restore a snapshot", restore, store.size() > 0);
    menu.addSubMenu ("Delete a snapshot", remove, store.size() > 0);
    return menu;
}

void MainComponent::addScenesMenu (juce::PopupMenu& menu)
{
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::StringArray names;
    if (const juce::ScopedTryLock sl (session.lock); sl.isLocked())
        for (const auto& scene : session.scenes) names.add (scene->name);
    menu.addSectionHeader ("Mixer scenes");
    menu.addItem ("Save the mix as a scene...", [safe]
    {
        if (safe == nullptr || safe->refuseWhileBusy()) return;
        juce::String offered;
        {
            const juce::ScopedLock sl (safe->session.lock);
            for (int n = 1; offered.isEmpty() || safe->session.findSceneLocked (offered) >= 0; ++n) offered = "Scene " + juce::String (n);
        }
        safe->arrange.askText ("Save the mix as a scene", "The faders, pans, mutes, sends and bypasses as they are now, under the name", offered, [safe] (const juce::String& name)
        {
            // on the next message, when this box is gone: the save may ask a question of its own
            juce::MessageManager::callAsync ([safe, name] { if (safe != nullptr) safe->saveSceneNamed (name); });
        });
    });
    juce::PopupMenu recall, rename, remove;
    for (const auto& name : names)
    {
        recall.addItem (name, [safe, name] { if (safe != nullptr) safe->recallSceneNamed (name); });
        rename.addItem (name, [safe, name] { if (safe != nullptr) safe->renameSceneAsked (name); });
        remove.addItem (name, [safe, name] { if (safe != nullptr) safe->deleteSceneNamed (name); });
    }
    menu.addSubMenu ("Recall a scene", recall, ! names.isEmpty());
    menu.addSubMenu ("Rename a scene", rename, ! names.isEmpty());
    menu.addSubMenu ("Delete a scene", remove, ! names.isEmpty());
}

bool MainComponent::saveSceneNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    juce::String existing, error;
    {
        const juce::ScopedLock sl (session.lock);
        if (const int at = session.findSceneLocked (name.trim()); at >= 0) existing = session.scenes[(size_t) at]->name;
    }
    if (existing.isNotEmpty())
    {
        const DialogBusy busy (dialogOpen);
        if (! askReplace || ! askReplace ("There is already a scene called '" + existing + "'. Replace it with the mix as it is now?")) return false;
    }
    const bool ok = editor.saveScene (name, existing.isNotEmpty(), error);
    if (! ok) showError (error);
    updateTitle();
    requestRefresh();
    return ok;
}

bool MainComponent::recallSceneNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    automation.forgetTracks();   // an open automation pass ends as its own undo step, before the recall's
    Editor::SceneRecall out;
    juce::String error;
    const bool ok = editor.recallScene (name, false, out, error);
    if (! ok) showError (error);
    else if (notify && (! out.skipped.empty() || ! out.automation.isEmpty()))
    {
        juce::StringArray lines;
        for (const auto& s : out.skipped) lines.add (s.where + ", " + s.item + ": " + s.reason);
        if (! out.automation.isEmpty()) lines.add ("Automation plays over: " + out.automation.joinIntoString (", "));
        notify ("The scene '" + name + "' is recalled, but for:\n" + lines.joinIntoString ("\n"));
    }
    updateTitle();
    requestRefresh();
    return ok;
}

void MainComponent::renameSceneAsked (const juce::String& name)
{
    if (refuseWhileBusy()) return;
    arrange.askText ("Rename scene", "The new name", name, [safe = juce::Component::SafePointer<MainComponent> (this), name] (const juce::String& text)
    {
        if (safe == nullptr) return;
        juce::String error;
        if (! safe->editor.renameScene (name, text, error)) safe->showError (error);
        safe->requestRefresh();
    });
}

bool MainComponent::deleteSceneNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    juce::String error;
    const bool ok = editor.deleteScene (name, error);
    if (! ok) showError (error);
    updateTitle();
    requestRefresh();
    return ok;
}

// The list is in the settings file, which the MCP server reads again before it answers list_recent.
void MainComponent::clearRecentProjects()
{
    settings.saveShared (opts.settingsFile, [] (Settings& s) { s.recentProjects.clear(); });
}

void MainComponent::showLibraryMenu()
{
    if (refuseWhileBusy()) return;
    auto menu = buildLibraryMenu();
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&libraryButton),
                        [safe = juce::Component::SafePointer<MainComponent> (this), recent = settings.recentProjects, templates = settings.templateFolder] (int id)
    {
        // the lists the menu was made from: a save may read the settings again while it is open
        if (safe == nullptr || id <= 0) return;
        auto& self = *safe;
        if (id >= recentBase && id < recentBase + 100 - 1 && id < templateBase)
        {
            const juce::File f (recent[id - recentBase]);
            self.openProjectRequested (f);
        }
        else if (id >= templateBase && id < chooseTemplateFolder)
        {
            int n = 0;
            for (const auto& f : juce::File (templates).findChildFiles (juce::File::findFiles, false, "*.olympus"))
                if (n++ == id - templateBase)
                {
                    self.askToDiscard ("Start from the template and lose them?", [safe, f] { if (safe != nullptr) safe->newFromTemplate (f); });
                    break;
                }
        }
        else if (id == chooseTemplateFolder)
        {
            if (self.dialogOpen) return;
            self.dialogOpen = true;
            self.chooser = std::make_unique<juce::FileChooser> ("The folder whose projects are the templates",
                                                                self.settings.templateFolder.isNotEmpty() ? juce::File (self.settings.templateFolder) : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory));
            self.chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories, [safe] (const juce::FileChooser& fc)
            {
                if (safe == nullptr) return;
                safe->dialogOpen = false;
                if (fc.getResult() == juce::File()) return;
                safe->settings.saveShared (safe->opts.settingsFile, [folder = fc.getResult().getFullPathName()] (Settings& s) { s.templateFolder = folder; });
            });
        }
        else if (id == clearRecentId)
        {
            self.clearRecentProjects();
        }
        else if (id == importDawprojectId)
        {
            self.chooseAndImportDawproject();
        }
        else if (id == saveSnapshotId)
        {
            if (self.refuseWhileBusy() || self.dialogOpen) return;
            self.dialogOpen = true;
            auto* box = new juce::AlertWindow ("Save a snapshot", "A name for this state of the project:", juce::MessageBoxIconType::NoIcon);
            box->addTextEditor ("name", self.freeSnapshotName(), {});
            box->addButton ("Save", 1, juce::KeyPress (juce::KeyPress::returnKey));
            box->addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
            box->enterModalState (true, juce::ModalCallbackFunction::create ([safe, box] (int result)
            {
                if (safe != nullptr) safe->dialogOpen = false;
                if (safe == nullptr || result != 1) return;
                // on the next message, when this box is gone: the save may ask a question of its own
                juce::MessageManager::callAsync ([safe, name = box->getTextEditorContents ("name")] { if (safe != nullptr) safe->saveSnapshotNamed (name); });
            }), true);
        }
        else if (id >= restoreBase && id < deleteBase)
        {
            const auto& store = self.snapshotList();
            if (id - restoreBase < store.size()) self.restoreSnapshotNamed (store.all()[(std::size_t) (id - restoreBase)].name);
        }
        else if (id >= deleteBase)
        {
            const auto& store = self.snapshotList();
            if (id - deleteBase < store.size()) self.deleteSnapshotNamed (store.all()[(std::size_t) (id - deleteBase)].name);
        }
    });
}

bool MainComponent::newFromTemplate (const juce::File& file)
{
    const auto discarded = autosaveFile(); // the session this replaces, as OPEN does
    // the template is read and let go: the new project has no file, and the recent list and the last project do not name the template
    if (! openProject (file, false))
        return false;
    deleteUnlessDeclined (discarded);
    declinedAutosave = juce::File();
    {
        const juce::ScopedLock sl (session.lock);
        session.projectFile = juce::File();
        session.name = file.getFileNameWithoutExtension();
        session.dirty = true;
    }
    snapshotStore.clear();
    updateTitle();
    refreshNow();
    return true;
}

juce::String MainComponent::freeSnapshotName()
{
    const auto& store = snapshotList();
    const auto own = session.name.trim();
    const auto base = own.isEmpty() ? juce::String ("Snapshot") : own;
    auto name = base.substring (0, snapshots::kMaxNameChars).trim();
    for (int n = 2; store.find (name) >= 0; ++n)
    {
        const auto suffix = " " + juce::String (n);
        name = base.substring (0, snapshots::kMaxNameChars - suffix.length()).trim() + suffix;
    }
    return name;
}

bool MainComponent::saveSnapshotNamed (const juce::String& rawName)
{
    if (refuseWhileBusy()) return false;
    const auto name = rawName.trim();
    if (name.isEmpty() || name.length() > snapshots::kMaxNameChars) { showError ("Give the snapshot a name of 1 to " + juce::String (snapshots::kMaxNameChars) + " characters."); return false; }
    snapshotStore.syncFromDisk (session.projectFile);
    const int at = snapshotStore.find (name);
    if (at < 0 && snapshotStore.size() >= snapshots::kMaxSnapshots) { showError ("There are " + juce::String (snapshots::kMaxSnapshots) + " snapshots: delete one first."); return false; }
    if (at >= 0)
    {
        const DialogBusy busy (dialogOpen);
        if (! askReplace || ! askReplace ("There is already a snapshot called '" + snapshotStore.all()[(std::size_t) at].name + "'. Replace it with the project as it is now?"))
            return false;
    }
    snapshots::Snapshot sn;
    sn.name = name;
    sn.created = juce::Time::getCurrentTime().toISO8601 (true);
    sn.project = session.projectFile;
    sn.xml = editor.captureSnapshot();
    if (sn.xml == nullptr) { showError ("The project could not be captured."); return false; }
    sn.bytes = (int) sn.xml->toString().getNumBytesAsUTF8();
    sn.onDisk = session.projectFile != juce::File();
    juce::String error;
    if (sn.onDisk && ! snapshots::Store::writeFile (sn, session.projectFile, error)) { showError (error); return false; }
    snapshotStore.put (std::move (sn));
    return true;
}

bool MainComponent::restoreSnapshotNamed (const juce::String& name)
{
    if (refuseWhileBusy()) return false;
    if (recorder.isRecording()) { showError ("Stop the recording before you restore a snapshot."); return false; }
    const int at = snapshotList().find (name);
    if (at < 0) { showError ("There is no snapshot called '" + name + "'."); return false; }
    const auto sn = snapshotStore.all()[(std::size_t) at];
    if (sn.project != session.projectFile) { showError ("The snapshot '" + sn.name + "' was taken in another project file: its audio paths would point to the wrong folder."); return false; }
    // At another sample rate all its audio is converted, which can take seconds: the old project must not go on playing meanwhile.
    if (const double rate = sn.xml->getDoubleAttribute ("sampleRate"); rate > 0.0 && std::abs (rate - session.sampleRate) >= 0.5)
        source.playing = false;
    juce::String error;
    if (! editor.restoreSnapshot (*sn.xml, "Restore snapshot '" + sn.name + "'", error)) { showError (error); return false; }
    lastEditorHash = 0;
    arrange.clearSelection();
    tracksReordered();   // the snapshot may hold the tracks in another order
    refreshNow();
    return true;
}

bool MainComponent::deleteSnapshotNamed (const juce::String& name)
{
    const int at = snapshotList().find (name);
    if (at < 0) return false;
    juce::String error;
    if (snapshotStore.all()[(std::size_t) at].onDisk
        && ! snapshots::Store::deleteFileOf (snapshotStore.all()[(std::size_t) at].project, snapshotStore.all()[(std::size_t) at].name, error)) // beside the project it was taken in
    {
        showError (error);
        return false;
    }
    snapshotStore.remove (at);
    return true;
}

// An edit takes the session lock, which a render holds to its end (as ArrangeView::refusedByRender).
bool MainComponent::refusedByRender()
{
    if (! session.renderRunning()) return false;
    showError ("A render is running: wait for it or cancel it first.");
    return true;
}

bool MainComponent::refuseWhileBusy()
{
    if (refusedByRender())
        return true;
    if (loadingProject)
        return true;     // a project is being opened: its plugins are still being made
    if (closingTake)
        return true;     // a take's files are being closed on a slow disk: the session is what the take is placed on
    return dialogOpen;   // a dialog is open: its answer is the one that counts
}

// Puts the session's transport on the controls and the audio callback's copy of the loop and the end. The timer calls it; so does every
// action, so a button shows what it did at once.
void MainComponent::updateTransport()
{
    const bool playing = isPlaying();
    playButton.setToggleState (playing, juce::dontSendNotification);
    if (playButton.getButtonText() != (playing ? "Stop" : "Play")) playButton.setButtonText (playing ? "Stop" : "Play");
    recordButton.setToggleState (recorder.isRecording(), juce::dontSendNotification);
    loopButton.setToggleState (session.loopOn, juce::dontSendNotification);
    metronomeButton.setToggleState (session.metronomeOn, juce::dontSendNotification);
    punchButton.setToggleState (session.punchOn, juce::dontSendNotification);
    if (countInButton.getButtonText() != "COUNT " + juce::String (settings.countInBars))
        countInButton.setButtonText ("COUNT " + juce::String (settings.countInBars));
    snapButton.setToggleState (session.snapOn, juce::dontSendNotification);
    mixerButton.setToggleState (mixer.isVisible(), juce::dontSendNotification);
    if (gridBox.getSelectedItemIndex() != (int) session.grid) gridBox.setSelectedItemIndex ((int) session.grid, juce::dontSendNotification);
    // the meter at the playhead; with several meters the box is read-only, as the tempo field is with several tempos
    const MeterPoint meter = session.tempo.meterAtBeat (session.tempo.samplesToBeats ((double) position()));
    showSignature (meter.numerator, meter.denominator);
    const bool singleMeter = session.tempo.meters.size() <= 1;
    if (signatureBox.isEnabled() != singleMeter) signatureBox.setEnabled (singleMeter);
    undoButton.setEnabled (editor.canUndo());
    redoButton.setEnabled (editor.canRedo());

    // the device, as the top bar names it and its tooltip says what it means for the takes
    const auto summary = deviceSummary();
    if (deviceLabel.getText() != summary) deviceLabel.setText (summary, juce::dontSendNotification);
    const auto tip = device.running
        ? "Round trip about " + juce::String (roundTripMs(), 1) + " ms (input " + juce::String (device.inputLatency) + " + output "
              + juce::String (device.outputLatency) + " samples). Each take is placed earlier by that, and by the extra latency in the settings."
        : juce::String ("No audio device is running. Click Audio to choose the input and the output.");
    if (deviceLabel.getTooltip() != tip) deviceLabel.setTooltip (tip);

    if (! bpmField.hasKeyboardFocus (true))
    {
        // one tempo: the field sets it. Tempo changes: the field shows the tempo at the playhead, and the ruler's flags are where they are edited.
        const bool single = session.tempo.points.size() <= 1;
        const double bpm = single ? session.tempo.bpmAtBeat (0.0) : session.tempo.bpmAtSample ((double) position());
        const auto text = bpmText (bpm);
        if (bpmField.getText() != text) bpmField.setText (text, juce::dontSendNotification);
        bpmField.setReadOnly (! single);
    }
    const auto posText = positionText (session, position());
    const bool recNow = recorder.isRecording();
    const bool recChanged = recNow != lastRecordingState;
    if (posText != lastPositionText || recChanged)
    {
        lastPositionText = posText;
        lastRecordingState = recNow;
        repaint (positionBox);
    }
    if (recChanged || recNow)
        repaint ({ positionBox.getX() - 148, kRowC, 140, 28 });
    refreshMonitorStrip();
    refreshMasterFxButton();
    updateTitle();
}

void MainComponent::showSignature (int numerator, int denominator)
{
    const auto text = juce::String (numerator) + "/" + juce::String (denominator);
    if (! signatures.contains (text))
    {
        signatures.add (text);   // a signature set elsewhere (an agent, a project) is listed too
        signatureBox.clear (juce::dontSendNotification);
        for (int i = 0; i < signatures.size(); ++i)
            signatureBox.addItem (signatures[i], i + 1);
    }
    const int index = signatures.indexOf (text);
    if (signatureBox.getSelectedItemIndex() != index) signatureBox.setSelectedItemIndex (index, juce::dontSendNotification);
}

// Reads the tempo field: a number from 20 to 300 sets the tempo at beat 0 (one undo step). Anything else is refused and the field goes back.
void MainComponent::applyBpm()
{
    if (session.tempo.points.size() > 1) { updateTransport(); return; }   // read-only: the tempo at the playhead
    const auto text = bpmField.getText().trim();
    if (session.renderRunning())
    {
        // the field also applies when it loses the focus: nothing was typed then, so there is nothing to refuse
        const auto shown = bpmText (session.tempo.bpmAtBeat (0.0));
        bpmField.setText (shown, juce::dontSendNotification);
        if (text != shown) refusedByRender();
        return;
    }
    const double bpm = text.getDoubleValue();
    if (! text.containsOnly ("0123456789.") || text.isEmpty() || bpm < TempoMap::kMinBpm || bpm > TempoMap::kMaxBpm)
    {
        showError ("The tempo must be a number from 20 to 300 bpm.");
        bpmField.setText (bpmText (session.tempo.bpmAtBeat (0.0)), juce::dontSendNotification);
        return;
    }
    juce::String error;
    if (! editor.setTempo (0.0, bpm, error)) showError (error);
    bpmField.setText (bpmText (session.tempo.bpmAtBeat (0.0)), juce::dontSendNotification);
    updateTransport();
    arrange.repaint();
}

// Everything the arrangement shows is taken from the session again: its headers, its meters, the transport and the title.
void MainComponent::refreshNow()
{
    cancelPendingUpdate();
    syncTransport();
    arrange.refresh();
    if (pianoRoll.isVisible())
        pianoRoll.refresh();
    if (mixer.isVisible())
        mixer.refresh();
    updateTransport();
    repaint();
}

// ---- the audio device ----------------------------------------------------------------------------------------------------------
std::vector<MainComponent::InputChoice> MainComponent::inputChoices (const DeviceState& state)
{
    std::vector<InputChoice> out;
    // The recorder meters and records the first Recorder::kMaxInputs device inputs, so the menu stops there too (an input past them is
    // refused by the recorder with its own reason, and the AUDIO dialog offers no more than this).
    const int highest = juce::jmin (state.activeInputs.getHighestBit(), Recorder::kMaxInputs - 1);
    for (int i = 0; i <= highest; ++i)
    {
        if (! state.activeInputs[i])
            continue;
        // the device's own name for the input, when it has one ("In 3: Guitar"); the number is the device's, as the take records it
        const auto name = i < state.inputNames.size() ? state.inputNames[i].trim() : juce::String();
        out.push_back ({ "In " + juce::String (i + 1) + (name.isNotEmpty() ? ": " + name : juce::String()), i, -1 });
        if (i + 1 < Recorder::kMaxInputs && state.activeInputs[i + 1])
            out.push_back ({ "In " + juce::String (i + 1) + "+" + juce::String (i + 2), i, i + 1 });
    }
    return out;
}

juce::String MainComponent::deviceSummary() const
{
    if (! device.running)
        return "no audio device";
    return "IN: " + (device.inputs > 0 && device.inputName.isNotEmpty() ? device.inputName : juce::String ("none"))
           + " / OUT: " + (device.outputs > 0 && device.outputName.isNotEmpty() ? device.outputName : juce::String ("none"))
           + " / " + juce::String (device.rate / 1000.0, 1) + " kHz / " + juce::String (device.bufferSize) + " smp";
}

double MainComponent::roundTripMs() const
{
    if (! device.running || device.rate <= 0.0)
        return 0.0;
    return 1000.0 * (double) (device.inputLatency + device.outputLatency) / device.rate;
}

// The device as the device manager has it now: running, its names, rate, buffer and active channels, and its latencies.
void MainComponent::readDevice()
{
    if (! opts.audioDevice)
        return; // the checks set their device (setDeviceForTest); there is no device manager to read
    DeviceState state;
    if (auto* current = deviceManager.getCurrentAudioDevice())
    {
        const auto setup = deviceManager.getAudioDeviceSetup();
        state.running = current->isPlaying();
        state.inputName = setup.inputDeviceName;
        state.outputName = setup.outputDeviceName;
        state.rate = current->getCurrentSampleRate();
        state.bufferSize = current->getCurrentBufferSizeSamples();
        state.activeInputs = current->getActiveInputChannels();
        state.inputNames = current->getInputChannelNames();
        state.inputs = state.activeInputs.countNumberOfSetBits();
        state.outputs = current->getActiveOutputChannels().countNumberOfSetBits();
        state.inputLatency = current->getInputLatencyInSamples();
        state.outputLatency = current->getOutputLatencyInSamples();
    }
    device = state;
    deviceRate = state.running ? state.rate : 0.0;
    // always in the log: a silent session is read from here (was a device opened, at which rate, with how many outputs)
    diag.write ("device: " + (deviceManager.getCurrentAudioDevice() == nullptr ? juce::String ("NONE") : state.outputName + " / in " + state.inputName)
                + " running=" + juce::String (state.running ? 1 : 0) + " rate=" + juce::String (state.rate) + " buffer=" + juce::String (state.bufferSize)
                + " outs=" + juce::String (state.outputs) + " ins=" + juce::String (state.inputs));
}

// A change of the device (the AUDIO dialog, or the device going away): the new state is read and kept, and a take that cannot go on ends.
// Message thread. The session takes the device's rate (Session::adoptRate): nothing when no device runs. A project's audio is converted once
// and the playhead keeps its place in seconds; the undo steps are cleared, since they hold the old rate.
void MainComponent::adoptDeviceRate()
{
    if (deviceRate <= 0.0)
        return;
    const double before = session.sampleRate;
    juce::String error;
    if (! session.adoptRate (deviceRate, error))
    {
        showError (error);
        return;
    }
    if (session.sampleRate == before)
        return;
    editor.clearUndo();
    // The playhead goes to the same moment in seconds at the new rate, read again now rather than before the (slow) conversion, which may
    // have left the transport further on. It is put in with a compare-exchange and retried while a block still being built moves it: that
    // advance only takes effect from the value the block loaded, so this store is not swallowed by it, and the scale is never taken from a
    // position that is already past. Message thread only; the callback never waits here.
    if (before > 0.0)
    {
        const auto scaledFrom = [this, before] (juce::int64 from)
        { return (juce::int64) std::llround ((double) from * session.sampleRate / before); };
        bool landed = false;
        for (int attempt = 0; attempt < 16 && ! landed; ++attempt)
        {
            const juce::int64 current = source.position.load();
            juce::int64 expected = current;
            landed = source.position.compare_exchange_strong (expected, scaledFrom (current));
        }
        if (! landed)   // a block kept moving the playhead while the retries ran out: the store goes in regardless. The device's rate wins
                        // over a seek that lands in the same moment here — a start redefines where the playhead is (the same second at the
                        // new rate), so the position it overtakes is not one anyone meant to keep. Nothing else puts it right.
            source.position.store (scaledFrom (source.position.load ()));
    }
    refreshNow();
}

void MainComponent::deviceChanged()
{
    readDevice();
    saveAudioState();
    updateTransport();
    repaint();
}

void MainComponent::changeListenerCallback (juce::ChangeBroadcaster*)
{
    deviceChanged();
    if (opts.audioDevice)
        enableMidiInputs();   // the device list may have changed: a new MIDI input is switched on too
}

// Every MIDI input the device manager lists is switched on, so a keyboard plugged in later is heard after the list changes (changeListenerCallback).
void MainComponent::enableMidiInputs()
{
    for (const auto& info : juce::MidiInput::getAvailableDevices())
        deviceManager.setMidiInputDeviceEnabled (info.identifier, true);
}

// MIDI thread. A channel message (two or three bytes) goes into the input FIFO with its arrival time: the
// producers are the MIDI threads (several devices at once), so they take the FIFO's producer lock; the audio thread takes none. Nothing is
// allocated here.
void MainComponent::handleIncomingMidiMessage (juce::MidiInput*, const juce::MidiMessage& message)
{
    const auto* d = message.getRawData();
    const int size = message.getRawDataSize();
    if (d == nullptr || size < 2 || size > 3)
        return;
    const int kind = d[0] & 0xF0;
    if (kind < 0x80 || kind > 0xE0)   // notes, controllers, both pressures, program changes and bends; no system message
        return;
    const std::uint8_t data2 = size == 3 ? d[2] : 0;
    const juce::SpinLock::ScopedLockType producer (session.inputMidiLock);
    session.inputMidiFifo.push (MidiFifo::MidiEvent { d[0], d[1], data2, 0, juce::Time::getMillisecondCounterHiRes() });
}

// The device's settings as XML text, saved with the other settings, so the device comes back as it was chosen.
void MainComponent::saveAudioState()
{
    if (auto xml = deviceManager.createStateXml())
        settings.audioDeviceState = xml->toString();
    settings.saveShared (opts.settingsFile);
}

void MainComponent::setDeviceForTest (const DeviceState& state)
{
    device = state;
    deviceRate = state.running ? state.rate : 0.0;
    io.prepareScratch (state.bufferSize);
    if (state.running && state.rate > 0.0)
        recorder.prepare (state.rate, state.bufferSize, state.activeInputs);
    updateTransport();
}

void MainComponent::showAudioSettings()
{
    if (! audioDialog)
    {
        // the inputs the dialog may switch on are exactly the ones the recorder meters and the IN menu offers (Recorder::kMaxInputs), so no
        // input can be chosen that a take then refuses
        // the MIDI input switches are shown too (showMidiInputOptions): the keyboards a MIDI track records from are chosen here
        audioDialog = std::make_unique<AudioDialog> (std::make_unique<juce::AudioDeviceSelectorComponent> (deviceManager, 0, Recorder::kMaxInputs, 0, 2, true, false, false, false));
        audioDialog->setLookAndFeel (&look);
        audioDialog->centreAroundComponent (this, audioDialog->getWidth(), audioDialog->getHeight());
    }
    audioDialog->setVisible (true);
    audioDialog->toFront (true);
}

// The IN menu of a track: the device's inputs, one at a time or in pairs, and the choice goes to the track (not an undo step).
void MainComponent::showInputMenu (int track)
{
    if (refusedByRender()) return;
    if (! juce::isPositiveAndBelow (track, (int) session.tracks.size())) return;
    const auto& current = *session.tracks[(size_t) track];
    juce::PopupMenu menu;
    const auto choices = inputChoices (device);
    if (! device.running)
        menu.addItem ("No audio device: choose the input with Audio", false, false, nullptr);
    else if (choices.empty())
        menu.addItem ("The device has no active input", false, false, nullptr);
    for (const auto& c : choices)
        menu.addItem (c.label, true, c.left == current.inputLeft && c.right == current.inputRight,
                      [safe = juce::Component::SafePointer<MainComponent> (this), track, c]
        {
            if (safe == nullptr) return;
            juce::String error;
            if (! safe->session.setTrackInput (track, c.left, c.right, error)) safe->showError (error);
            safe->requestRefresh();
        });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&arrange));
}

// ---- recording ------------------------------------------------------------------------------------------------------------------
juce::File MainComponent::recordingFolder() const
{
    if (opts.recordings != juce::File())
        return opts.recordings;
    const auto name = juce::File::createLegalFileName (session.name);
    if (session.projectFile != juce::File())
        return session.projectFile.getParentDirectory().getChildFile (name + " Recordings");
    const auto stamp = juce::Time::getCurrentTime().formatted ("%Y-%m-%d %H.%M.%S");
    return juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Olympus Recordings").getChildFile (name + " " + stamp);
}

// The latency the takes are placed earlier by: the device's input and output latency, the extra latency in the settings, the monitor
// chain's (what is heard late) and the longest track chain's (the tracks are delayed to line up with it, Session::updateLatenciesLocked,
// so the mix is heard that much late). Fixed at REC, so the take lines up with what was heard then.
void MainComponent::setTakeLatency()
{
    int chains = 0;
    {
        const juce::ScopedLock sl (session.lock);
        chains = session.maxLatency();
    }
    takeLatency = (juce::int64) device.inputLatency + device.outputLatency + settings.extraLatencySamples + session.monitorLatency() + chains;
    // a MIDI take is heard through the outputs, not the audio inputs: the input latency is not in its placement
    takeMidiLatency = (juce::int64) device.outputLatency + settings.extraLatencySamples + session.monitorLatency() + chains;
}

bool MainComponent::startRecording()
{
    if (recorder.isRecording())
        return true;
    // the last take's files are still being closed (a slow disk): the next take waits for them, as Recorder::start refuses it
    if (closingTake)
    {
        showError ("The last take is still being written: wait for it to be placed.");
        return false;
    }
    // A render holds the session's lock for its whole run, and the set-up below waits for it three times (the take's latency, the session's
    // prepare, the transport's copy): refused like every other action that runs while a render does (refuseWhileBusy).
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return false;
    }
    juce::String error;
    if (! device.running)
        error = "No audio device is running: choose the input and output device with Audio.";
    else if (device.inputs == 0)
        error = "The audio device has no input channels: choose an input device with Audio.";
    if (error.isNotEmpty())
    {
        showError (error);
        return false;
    }
    // Punch (F5): the range is fixed now and the transport is moved to two bars before its start (at the tempo there), so the take has a head
    // to hear; the take records from there, and the stop trims it to the range. The seek comes before the take starts (a take refuses it).
    takePunch.reset();
    {
        const juce::ScopedLock sl (session.lock);
        if (session.punchOn && session.punchEnd > session.punchStart)
            takePunch = std::make_pair (session.punchStart, session.punchEnd);
    }
    // Loop recording (F8): decided now and fixed for the take. Each pass of the loop becomes a take, so it needs layers, and the loop is not
    // recorded with a punch (the punch trims a take to its range; a loop has no such range). Its loop points are the take's own.
    takeLoop.reset();
    juce::int64 loopStartAtRec = 0, loopEndAtRec = 0;
    bool loopRec = false, layeredAtRec = false;
    {
        const juce::ScopedLock sl (session.lock);
        loopRec = session.loopOn && session.loopEnd > session.loopStart && ! takePunch.has_value();
        loopStartAtRec = session.loopStart;
        loopEndAtRec = session.loopEnd;
        layeredAtRec = session.layered;
    }
    if (loopRec && ! layeredAtRec)
    {
        // refused before the playhead moves, so it is where it was
        takePunch.reset();
        showError ("Loop recording needs layered clips (the lane menu's Layered clips): each pass is a take on top of the last.");
        return false;
    }
    // where the playhead was before the pre-roll seek: a refusal after the seek puts it back there
    const auto heldPosition = position();
    if (takePunch.has_value())
    {
        // two bars of the meter in force at the punch-in, before it
        const double punchBeat = session.tempo.samplesToBeats ((double) takePunch->first);
        const double preRollBeats = std::max (0.0, punchBeat - 2.0 * session.tempo.beatsPerBarAt (punchBeat));
        seek ((juce::int64) std::llround (session.tempo.beatsToSamples (preRollBeats)));
    }
    else if (loopRec && (heldPosition < loopStartAtRec || heldPosition >= loopEndAtRec))
    {
        // the take begins inside the loop: the playhead is moved to its start first, as the punch's pre-roll does
        seek (loopStartAtRec);
    }
    if (loopRec)
        takeLoop = std::make_pair (loopStartAtRec, loopEndAtRec);
    takeFrom = position();
    setTakeLatency();
    syncTransport();
    session.prepare (false);
    // the audio thread reads the take's loop points with loopRecording: they are stored before the recorder starts (beginRecording)
    source.takeLoopStart.store (loopStartAtRec);
    source.takeLoopEnd.store (loopEndAtRec);
    source.loopRecording.store (loopRec);
    // recordStarting: the blocks that arrive until the files are open are counted as skipped, not written. Recorder::start clears this
    // take's start and its counters and raises the flag itself, after the clear and before it opens the files, so a block counted in the
    // window is not erased by the count; it is let go of here, once the take began or was refused.
    if (! beginRecording (recorder, session, recordingFolder(), device.rate, error, &recordStarting))
    {
        recordStarting = false;
        takePunch.reset();
        takeLoop.reset();
        source.loopRecording.store (false);
        seek (heldPosition);
        showError (error);
        return false;
    }
    if (settings.countInBars > 0)
    {
        // The count-in (F5): a copy of the session's tempo reduced to the tempo at the record position, from beat 0. The map is written
        // before countInLeft is stored (which the audio thread reads first), and not while the audio thread is inside the click.
        const int bars = juce::jlimit (1, 2, settings.countInBars);
        TempoMap clickMap;
        {
            const juce::ScopedLock sl (session.lock);
            clickMap = session.tempo;
        }
        const double bpm = clickMap.bpmAtBeat (clickMap.samplesToBeats ((double) takeFrom));
        clickMap.points.assign (1, TempoPoint { 0.0, bpm });
        // and the metre in force there, from bar 1: the clicks count its beats and accent its bar
        const MeterPoint meter = clickMap.meterAtBeat (clickMap.samplesToBeats ((double) takeFrom));
        clickMap.meters.assign (1, MeterPoint { 1, meter.numerator, meter.denominator });
        const double beatsPerBar = TempoMap::beatsPerBarOf (meter);
        const auto total = (juce::int64) std::llround (clickMap.beatsToSamples (bars * beatsPerBar));
        // The wait is bounded (500 ms of one-millisecond sleeps). The audio thread sets countInReading only inside the one callback that
        // reads the map, so an expiry cannot normally happen; if it does, the take is stopped and REC is refused.
        int waited = 0;
        while (source.countInReading.load() && waited < 500)
        {
            juce::Thread::sleep (1);
            ++waited;
        }
        if (source.countInReading.load())
        {
            recordStarting = false;
            stopRecording();
            takePunch.reset();
            seek (heldPosition);
            showError ("The audio device did not answer: try REC again.");
            return false;
        }
        source.countInMap = clickMap;
        source.countInTotal = total;
        source.countInLeft.store (total);
    }
    source.playing = true;
    session.recording = true;
    recordStarting = false;
    session.dirty = true;   // a take's WAV is on disk from its first block: the project is dirty now, so a quit asks and the autosave runs
    {
        const juce::ScopedLock sl (session.lock);
        arrange.recordingTracks.clear();
        takeMidiTracks.clear();
        for (int i = 0; i < (int) session.tracks.size(); ++i)
            if (session.tracks[(size_t) i]->armed)
            {
                arrange.recordingTracks.push_back (i);
                if (session.tracks[(size_t) i]->isMidi && ! session.tracks[(size_t) i]->isBus())
                    takeMidiTracks.push_back (i);
            }
    }
    arrange.recordingFrom = arrange.recordingTo = (double) takeFrom;
    updateTransport();
    return true;
}

void MainComponent::toggleRecord()
{
    if (recorder.isRecording()) stopRecording();
    else startRecording();
    updateTransport();
}

void MainComponent::runBehindOverlay (const std::function<void()>& job, const juce::String& text)
{
    struct Released
    {
        MainComponent& m;
        ~Released()
        {
            m.closingTake = false;
            m.loadingOverlay.setVisible (false);
            m.diag.loading.store (false);
            m.diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());   // the window answered: the watchdog's clock starts now
        }
    } released { *this };
    runPumpedIfSlow (job, 100, [this, &text]
    {
        closingTake = true;
        juce::PopupMenu::dismissAllActiveMenus();   // the overlay cannot cover a menu, and its action would edit the session
        diag.loading.store (true);   // the freeze watchdog does not sample this wait (as for a load, Diagnostics.h)
        loadingOverlay.text = text;
        loadingOverlay.toFront (false);
        loadingOverlay.setVisible (true);
    });
}

// Ends the takes, waits for their files to be written, and places them: one undo step, the first clip selected and the view on it. A take
// that stopped with the device is kept as it is; `problem` is shown after.
void MainComponent::stopRecording (const juce::String& problem)
{
    if (! recorder.isRecording())
        return;
    source.countInLeft.store (0);   // a stop during the count-in: the take has no frames, so it is no clip and no error
    source.playing = false;
    // the transport's position at the stop: a note still held ends there (finishRecordingTakes)
    const juce::int64 stopAt = position();
    // the MIDI take ends now, before the files close: what is played while a slow disk is written is not part of the take
    session.midiRecorder.stop();
    // Closing the files flushes the writers' FIFOs, which on a slow disk takes seconds: it runs on a worker, and if it is still running after
    // 100 ms the window shows that it is writing and keeps answering (closingTake holds the actions a project load holds). The takes are placed
    // after it returns, as before, so the caller sees a synchronous stop.
    const auto takes = recorder.stop ([this] (const std::function<void()>& job) { runBehindOverlay (job, "Writing the take"); });
    source.loopRecording.store (false);   // the take is over: the transport's wrap is its loop again, which is off while not recording
    session.recording = false;
    // the MIDI take's events are read here, on the message thread (MidiRecorder::stop, above, waited for a push in flight)
    std::vector<MidiRecorder::Event> midi;
    session.midiRecorder.drainAll (midi);
    const juce::int64 midiLost = session.midiRecorder.lostEvents();
    // where the take really began (the playhead of its first block, which stop() waited for) and how much of its head never got written
    // because the files were still opening. The first is -1 when no block ran, the second 0 when the window cost nothing.
    const juce::int64 heard = recorder.takeStartSample();
    const juce::int64 headSkipped = recorder.samplesSkippedWhileOpening();
    finishRecordingTakes (takes, heard, headSkipped, problem, midi, midiLost, stopAt);
}

void MainComponent::finishRecordingTakes (const std::vector<Recorder::Finished>& takes, juce::int64 heard, juce::int64 headSkipped,
                                          const juce::String& problem, const std::vector<MidiRecorder::Event>& midi, juce::int64 midiLost,
                                          juce::int64 stopAt)
{
    const juce::int64 start = heard >= 0 ? heard : takeFrom;
    const juce::int64 begin = juce::jmax ((juce::int64) 0, start - takeLatency);

    juce::String error;
    std::vector<ClipRef> placed;
    std::vector<MidiClipRef> placedMidi;
    // the audio takes and the MIDI clips are one undo step: the gesture is open over both
    {
        Editor::Gesture gesture (editor, "Record");
        // a loop take's passes are 100 ms at the least: a shorter pass is too little to hear (loopPasses drops it)
        const auto minPass = (juce::int64) std::llround (device.rate * 0.1);
        if (! finishRecording (takes, start, (int) takeLatency, editor, error, &placed, takePunch ? &*takePunch : nullptr,
                               takeLoop ? &*takeLoop : nullptr, minPass) && error.isEmpty())
            error = "A take could not be placed on its track.";
        if (! midi.empty())
        {
            TempoMap map;
            {
                const juce::ScopedLock sl (session.lock);
                map = session.tempo;
            }
            juce::String midiError;
            const juce::int64 wrapAt = takeLoop ? takeLoop->second : -1;
            if (! finishMidiRecording (midi, stopAt, takeMidiLatency, takeMidiTracks, map, editor, midiError, &placedMidi, takePunch ? &*takePunch : nullptr, wrapAt) && error.isEmpty())
                error = midiError;
        }
    }
    takePunch.reset();
    takeLoop.reset();
    takeMidiTracks.clear();
    for (const auto& take : takes)
        if (take.frames > 0) { session.dirty = true; break; }   // a take that placed nothing changes nothing
    if (! placedMidi.empty())
        session.dirty = true;

    // the clips the takes actually became, in the order of the takes: not any clip that happens to start at the same sample, which would
    // win the selection when a take was skipped and scroll the view to a clip the user never recorded
    ClipRef first;
    {
        const juce::ScopedLock sl (session.lock);
        for (const auto& ref : placed)
            if (ref.valid() && juce::isPositiveAndBelow (ref.track, (int) session.tracks.size())
                && juce::isPositiveAndBelow (ref.clip, (int) session.tracks[(size_t) ref.track]->clips.size()))
            {
                first = ref;
                break;
            }
    }
    arrange.recordingFrom = arrange.recordingTo = -1.0;
    arrange.recordingTracks.clear();
    if (first.valid())
        arrange.selected = first;
    else if (! placedMidi.empty())
    {
        arrange.selectedMidi = placedMidi.front();   // a MIDI take: its clip is the one selected
    }
    arrange.scrollTo (begin);
    syncTransport();
    refreshNow();

    juce::StringArray problems;
    if (error.isNotEmpty()) problems.add (error);
    // the disk problems of the takes: the samples lost where the disk could not keep up (the largest of the takes, which hear the same blocks), and a file
    // whose writes failed (it keeps what was written)
    // Dropped frames are not written, so a lossy take is shorter by that much and what follows the loss sits that much early: no silence is
    // padded in. Several takes that lost samples name their tracks; the largest loss is the one reported by number.
    juce::int64 lost = 0;
    juce::StringArray lossTracks;
    juce::String largestTrack;
    for (const auto& take : takes)
    {
        const bool validTrack = juce::isPositiveAndBelow (take.track, (int) session.tracks.size());
        const juce::String trackName = validTrack ? session.tracks[(size_t) take.track]->name : ("Track " + juce::String (take.track + 1));
        if (take.lost > lost) { lost = take.lost; largestTrack = trackName; }
        if (take.lost > 0 && validTrack) lossTracks.add (trackName);
        if (take.failed) problems.add ("The take could not be written: " + take.file.getFullPathName());
    }
    // the MIDI events the take had no room for (MidiRecorder's ring): the notes after them are missing
    if (midiLost > 0)
        problems.add (juce::String (midiLost) + " MIDI events were lost because the take had no room for them: the notes they made are missing.");
    if (lost > 0)
    {
        const double ms = device.rate > 0.0 ? 1000.0 * (double) lost / device.rate : 0.0;
        const juce::String amount = juce::String (lost) + " samples (" + juce::String (ms, 0) + " ms) of the take";
        lossTracks.removeString (largestTrack);
        const juce::String where = lossTracks.size() > 0
            ? " on track '" + largestTrack + "' (the largest loss; the takes on " + lossTracks.joinIntoString (", ") + " lost some too)"
            : juce::String();
        problems.add (amount + where + " were lost because the disk could not keep up: the take is shorter by that much and what follows the loss sits that much early.");
    }
    // the head the start cost (the files opening, or the device's start guard): those frames of input were never pushed to the takes, so
    // the take begins where its first frame was written (named as a loss is, because it is one; nothing is padded in)
    if (headSkipped > 0)
    {
        const double ms = device.rate > 0.0 ? 1000.0 * (double) headSkipped / device.rate : 0.0;
        problems.add (juce::String (headSkipped) + " samples (" + juce::String (ms, 0) + " ms) at the head of the take were not written before the take could run: the take begins where its first frame was written.");
    }
    if (problem.isNotEmpty()) problems.add (problem);
    if (problems.size() > 0)
        showError (problems.joinIntoString ("\n"));
}

// The timer's part of a take: the strip grows from where it began to the playhead, and a device that stopped ends it. Also what the
// arrangement's meters show (the inputs of an armed track while the transport is stopped or recording).
void MainComponent::updateRecording()
{
    if (deviceStopped.exchange (false))
    {
        if (recorder.isRecording())
            stopRecording ("The audio device stopped while recording: the take was kept up to where it stopped.");
        readDevice();
        updateTransport();
    }
    if (! recorder.isRecording())
        return;
    const juce::int64 heard = recorder.takeStartSample();
    arrange.recordingFrom = (double) (heard >= 0 ? heard : takeFrom);
    arrange.recordingTo = (double) position();
    repaint ({ positionBox.getX() - 148, kRowC, 140, 28 });
}

// The engine report, on the timer (Diagnostics.h). A run is a play or record: the tick that first sees it resets the engine stats and takes
// the baselines of the lock's misses and the callback's overruns (those counters are not zeroed: the log and the probe read them), and every
// figure of its report is what happened since. The worst FIFO fill is sampled on every tick of the run, so the stop report keeps it.
void MainComponent::updateEngineReport (double nowMs)
{
    const bool active = isPlaying() || recorder.isRecording();
    if (! active && ! engineRunning)
        return;
    if (diag.file == juce::File() || session.renderRunning())
        return;   // the checks and the probe keep no log; a render holds the session's lock, so nothing is read while it runs
    const bool starting = active && ! engineRunning;
    const bool stopping = ! active && engineRunning;
    const bool due = active && nowMs - engineReportAt >= 1000.0;
    if (! starting && ! stopping && ! due)
    {
        engineRunWorstFill = juce::jmax (engineRunWorstFill, recorder.ringFillPercent());
        return;
    }
    EngineReport r;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;   // nothing above has changed: the next tick tries again
        if (starting)
        {
            session.resetEngineStats();
            engineRunMissed = session.missedBlocks.load();
            engineRunOverruns = diag.overruns.load();
            engineRunWorstFill = 0.0;
            engineRunning = true;
        }
        engineRunWorstFill = juce::jmax (engineRunWorstFill, recorder.ringFillPercent());
        const auto& whole = session.engineStats.whole;
        r.blocksTimed = whole.blocks;
        if (whole.blocks > 0)
            r.loadPercentAverage = 100.0 * whole.loadSum / (double) whole.blocks;
        r.loadPercentPeak = 100.0 * whole.loadPeak;
        r.overBudgetBlocks = session.engineStats.overBudget;
        const auto missedNow = session.missedBlocks.load();
        if (missedNow < engineRunMissed) engineRunMissed = missedNow;   // a reset under the run (a new project): count from there
        r.missedBlocks = missedNow - engineRunMissed;
        r.writtenAt = juce::Time::currentTimeMillis();
        r.project = session.projectFile.getFullPathName();
        const auto nodes = session.engineNodesLocked();
        if (! nodes.empty())
            r.slowestNode = nodes.front().name;
    }
    const auto overrunsNow = diag.overruns.load();
    if (overrunsNow < engineRunOverruns) engineRunOverruns = overrunsNow;
    r.overruns = overrunsNow - engineRunOverruns;
    r.droppedSamples = recorder.samplesDropped();
    r.ringFillPercent = engineRunWorstFill;
    // the file is written outside the lock: the audio thread's try-lock would miss blocks while it waited on the disk
    const auto file = diag.file.getSiblingFile ("engine.json");
    if (! writeEngineReport (file, r))
        diag.write ("engine report: cannot write " + file.getFullPathName());
    engineReportAt = nowMs;
    if (stopping)
        engineRunning = false;
}

// The master section, on the timer. The session's peaks are read here and only here (exchange resets them). They are read before the device's
// output ceiling, so an over shows on CLIP although the device is held at full scale.
void MainComponent::updateMaster (double nowMs)
{
    const float left = session.masterPeakL.exchange (0.0f), right = session.masterPeakR.exchange (0.0f);
    const float peak = juce::jmax (left, right);
    const float prevL = masterLeft.level, prevLH = masterLeft.hold;
    const float prevR = masterRight.level, prevRH = masterRight.hold;
    masterLeft.add ((float) dbOf (left));
    masterRight.add ((float) dbOf (right));
    if (peak >= 1.0f)
        clipLatched = true;             // a sample at or over full scale (0 dBFS): latched until clicked or a new project
    if (masterClipLamp.lit != clipLatched)
    {
        masterClipLamp.lit = clipLatched;
        masterClipLamp.repaint();
    }
    // the peak read-out: the highest peak of the last kMasterHoldMs, then the current one
    const float db = (float) dbOf (peak);
    if (db >= masterHoldDb || nowMs - masterHoldMs >= kMasterHoldMs)
    {
        masterHoldDb = db;
        masterHoldMs = nowMs;
    }
    const auto peakText = masterHoldDb <= -100.0f ? juce::String ("-inf dB") : juce::String (masterHoldDb, 1) + " dB";
    if (masterPeakLabel.getText() != peakText)
        masterPeakLabel.setText (peakText, juce::dontSendNotification);
    // the live loudness: atomics only, written by the audio thread, so no lock here
    const auto lufsText = [] (double lufs)
    {
        return lufs <= -119.5 ? juce::String ("-inf") : juce::String (lufs, 1);
    };
    const auto liveText = "M " + lufsText (session.liveLoudness.momentaryLufs()) + "  S " + lufsText (session.liveLoudness.shortTermLufs())
                          + "  I " + lufsText (session.liveLoudness.integratedLufs()) + " LUFS";
    if (liveLoudnessLabel.getText() != liveText)
        liveLoudnessLabel.setText (liveText, juce::dontSendNotification);
    updateMasterFader();
    if (std::abs (masterLeft.level - prevL) > 1e-4f || std::abs (masterLeft.hold - prevLH) > 1e-4f
        || std::abs (masterRight.level - prevR) > 1e-4f || std::abs (masterRight.hold - prevRH) > 1e-4f)
        repaint (masterBarLeft.getUnion (masterBarRight).expanded (2.0f, 2.0f).toNearestInt()); // the meter's bars
}

void MainComponent::clearMasterClip()
{
    clipLatched = false;
    masterClipLamp.lit = false;
    masterClipLamp.repaint();
    mixer.clearMasterClip();
}

// The fader shows the session's gain (undo, a project, the server): it is not moved while the user drags it, and not while a block or a render
// holds the lock (the next tick looks again).
void MainComponent::updateMasterFader()
{
    if (masterFader.isMouseButtonDown())
        return;
    const auto rev = session.revision.load (std::memory_order_acquire);
    if (rev == lastMasterRevision)
        return;
    const juce::ScopedTryLock sl (session.lock);
    if (! sl.isLocked())
        return;
    lastMasterRevision = rev;
    // within 0.05 dB is the same gain: the slider snaps to its interval (0.01), and a tighter test would set it again on every tick
    if (std::abs (masterFader.getValue() - (double) session.masterDb) > 0.05)
    {
        masterFader.setValue (session.masterDb, juce::dontSendNotification);
        masterFader.setTooltip (masterTooltip (masterFader.getValue()));
    }
}

void MainComponent::refreshMasterFxButton()
{
    if (session.renderRunning())
        return;
    const auto rev = session.revision.load (std::memory_order_acquire);
    if (rev == lastMasterFxRevision)
        return;
    const juce::ScopedTryLock sl (session.lock);
    if (! sl.isLocked())
        return;
    lastMasterFxRevision = rev;
    const int n = (int) session.masterChain.size();
    const auto text = n > 0 ? ("FX (" + juce::String (n) + ")") : juce::String ("FX");
    if (masterFxButton.getButtonText() != text)
        masterFxButton.setButtonText (text);
    const bool lit = n > 0;
    if (masterFxButton.getToggleState() != lit)
        masterFxButton.setToggleState (lit, juce::dontSendNotification);
    juce::String tip;
    if (n == 0)
    {
        tip = "Master bus FX chain";
    }
    else
    {
        juce::StringArray names;
        for (const auto& s : session.masterChain)
            names.add (s->plugin + (s->instance == nullptr ? " (not installed)" : s->bypass ? " (bypassed)" : "") + slotWetSuffix (s->wet));
        tip = "Master bus FX chain: " + names.joinIntoString (", ");
    }
    if (masterFxButton.getTooltip() != tip)
        masterFxButton.setTooltip (tip);
}

// ---- actions -----------------------------------------------------------------------------------------------------------------
void MainComponent::newProject()
{
    stopRecording();
    deleteAutosaves();   // the session it replaces is gone: its autosave goes with it
    closeTrackEditors();
    source.halt();
    session.newProject ("Untitled");
    session.liveLoudness.requestReset();
    snapshotStore.clear();
    lastEditorHash = 0;
    loadedProjectMtime = {};
    editor.clearUndo();
    editor.clearClipboard();
    clearMasterClip();   // a new project starts with no CLIP latched
    adoptDeviceRate();
    seek (0);
    arrange.clearSelection();
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
    arrange.zoom = ArrangeView::kDefaultZoom;
    arrange.scrollTo (0);
    refreshNow();
}

bool MainComponent::openProject (const juce::File& file, bool remember)
{
    if (! file.existsAsFile())
    {
        showError (file.getFileName() + " could not be found.");
        return false;
    }
    projectSkipped = false;   // the user opened one: the note about the last start's project is no longer news
    stopRecording();
    closeTrackEditors();
    source.halt();
    if (loadingProject)
        return false;
    juce::String error;
    // Making the plugins is the slow part (a sample library scans its files while it starts, 30 s in one project): the window says which one
    // and keeps answering, since the plugins must still be made on this thread. Each one's time goes to the diagnostics log.
    loadingProject = true;
    diag.loading.store (true);   // the freeze watchdog does not sample a load (Diagnostics.h)
    loadingOverlay.text = "Opening " + file.getFileNameWithoutExtension();
    loadingOverlay.toFront (false);
    loadingOverlay.setVisible (true);
    const auto began = juce::Time::getMillisecondCounterHiRes();
    session.onLoadProgress = [this, &file] (const Session::LoadProgress& p)
    {
        diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());
        if (p.ms >= 0.0)
            diag.write ("load: " + p.plugin + " took " + juce::String (juce::roundToInt (p.ms)) + " ms (" + juce::String (p.done) + "/"
                        + juce::String (p.total) + ")");
        loadingOverlay.text = "Opening " + file.getFileNameWithoutExtension() + "\n\n" + (p.ms < 0.0 ? "Loading " : "Loaded ") + p.plugin
                              + "   (" + juce::String (p.done) + " of " + juce::String (p.total) + ")";
        loadingOverlay.repaint();
        if (isShowing())
            juce::MessageManager::getInstance()->runDispatchLoopUntil (1);
    };
    const bool loaded = session.load (file, error);
    session.onLoadProgress = nullptr;
    loadingProject = false;
    diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());   // the window is answering again: the watchdog's clock starts now
    diag.loading.store (false);
    loadingOverlay.setVisible (false);
    diag.write ("load: " + file.getFileName() + " opened in " + juce::String (juce::roundToInt (juce::Time::getMillisecondCounterHiRes() - began))
                + " ms, ok=" + juce::String (loaded ? 1 : 0));
    if (! loaded)
    {
        showError (error);
        return false;
    }
    session.liveLoudness.requestReset();
    if (session.hasMissingAudio())
    {
        const auto searchRoot = file.getParentDirectory().getParentDirectory();
        if (searchRoot.isDirectory())
        {
            juce::String rescanErr;
            session.rescanMissingAudio (searchRoot, rescanErr);
        }
    }
    lastEditorHash = 0;
    loadedProjectMtime = file.getLastModificationTime();
    editor.clearUndo();
    editor.clearClipboard();
    clearMasterClip(); // a project opened starts with no CLIP latched, as NEW does
    adoptDeviceRate(); // a project at another rate is converted to the device's
    arrange.clearSelection();
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
    seek (0);
    if (remember)
    {
        settings.lastProject = file.getFullPathName();
        settings.saveShared (opts.settingsFile, [&file] (Settings& s) { s.addRecent (file.getFullPathName()); });
    }
    snapshotStore.clear();   // the snapshots of the project before are not this one's
    refreshNow();
    arrange.zoomToFit();
    arrange.repaint();
    if (session.warnings.size() > 0)
    {
        auto msg = "Opened with notes:\n\n" + session.warnings.joinIntoString ("\n");
        if (session.hasMissingAudio())
            msg += "\n\nTip: Right-click any MISSING AUDIO clip to locate its file or rescan a folder.";
        showError (msg);
    }
    return true;
}

void MainComponent::openProjectRequested (const juce::File& file)
{
    if (refuseWhileBusy()) return;
    askToDiscard ("Open another project and lose them?", [safe = juce::Component::SafePointer<MainComponent> (this), file]
    {
        if (safe == nullptr) return;
        safe->openInPlace (file);
    });
}

// OPEN, once the session it replaces was saved or discarded. A failed open keeps that session's autosave: only an open that happened
// discards the work. The autosave of the project itself is offered after it, as the start does.
void MainComponent::openInPlace (const juce::File& file)
{
    const auto discarded = autosaveFile();
    if (! openProject (file)) return;
    deleteUnlessDeclined (discarded);
    declinedAutosave = juce::File();
    offerRecovery (true);
}

bool MainComponent::saveProject()
{
    if (session.projectFile == juce::File()) { saveProjectAs(); return false; }
    return saveTo (session.projectFile);
}

void MainComponent::saveProjectAs (std::function<void (bool)> done)
{
    const auto start = session.projectFile == juce::File() ? juce::File::getSpecialLocation (juce::File::userDocumentsDirectory) : session.projectFile;
    chooseSaveFile ("Save the project", start, [safe = juce::Component::SafePointer<MainComponent> (this), done] (const juce::File& file)
    {
        if (safe == nullptr) return;
        bool saved = false;
        if (file != juce::File())
        {
            const auto target = withProjectExtension (file);
            bool go = true;
            // the chooser asked about the name as it was typed, not about the one with the extension added
            if (target != file && target != safe->session.projectFile && target.existsAsFile())
            {
                const DialogBusy busy (safe->dialogOpen);
                go = safe->askReplace && safe->askReplace (target.getFileName() + " already exists. Replace it?");
            }
            saved = go && safe->saveTo (target);
        }
        if (done) done (saved);
    });
}

bool MainComponent::saveTo (const juce::File& file)
{
    const juce::File before = session.projectFile;   // the file this session was saved to until now (none when untitled)
    juce::String error;
    if (! session.save (file, error)) { showError (error); return false; }
    lastEditorHash = 0;
    loadedProjectMtime = file.getLastModificationTime();
    settings.lastProject = file.getFullPathName();
    settings.saveShared (opts.settingsFile, [&file] (Settings& s) { s.addRecent (file.getFullPathName()); });
    const auto kept = declinedAutosave;
    declinedAutosave = juce::File();
    deleteAutosaves();   // the project is on disk: its autosave is no longer news
    // Save As: the old project's autosave holds this session's work too, so it goes; an untitled session's autosave goes with its first save
    // (one that OPEN offered and the user declined is other work: it stays with the old project)
    if (before != juce::File() && before != file && autosaveFileFor (before) != kept) autosaveFileFor (before).deleteFile();
    if (before == juce::File()) untitledAutosaveFile().deleteFile();
    updateTitle();
    return true;
}

void MainComponent::addTracks (const juce::StringArray& files) { importFiles (files, -1, 0); }

void MainComponent::importFiles (const juce::StringArray& files, int track, juce::int64 at)
{
    juce::StringArray problems;
    juce::int64 next = juce::jmax ((juce::int64) 0, at);
    for (const auto& f : files)
    {
        const juce::File file (f);
        // a MIDI file always becomes new tracks at `at`: its tracks are its own, not a clip to place on one
        if (file.hasFileExtension ("mid;midi"))
        {
            juce::String midiError;
            if (! editor.importMidiFile (file, at, -1, false, midiError))
                problems.add (midiError);
            continue;
        }
        const bool fresh = track < 0;
        int target = track;
        if (fresh)
        {
            juce::String loadErr;
            if (session.loadPooled (file, loadErr) == nullptr)
            {
                problems.add (loadErr);
                continue;
            }
            // each file is a track of its own, its clip at `at`
            target = editor.addEmptyTrack (file.getFileNameWithoutExtension());
            next = juce::jmax ((juce::int64) 0, at);
        }
        juce::String error;
        const auto clip = editor.addClip (target, file, next, 0, 0, error);
        if (! clip.valid())
        {
            problems.add (error);
            if (fresh)
            {
                juce::String ignored;
                editor.removeTrack (target, ignored);
            }
            continue;
        }
        // files dropped on one track follow each other
        const juce::ScopedLock sl (session.lock);
        next = session.tracks[(size_t) target]->clips[(size_t) clip.clip].end();
    }
    refreshNow();
    if (problems.size() > 0)
        showError (problems.joinIntoString ("\n"));
}

void MainComponent::addEmptyTrack()
{
    editor.addEmptyTrack ({});
    refreshNow();
}

void MainComponent::addMidiTrack()
{
    editor.addMidiTrack ({});
    refreshNow();
}

void MainComponent::addBusTrack()
{
    juce::String error;
    if (editor.addBusTrack ({}, error) < 0 && error.isNotEmpty())
        showError (error);
    refreshNow();
}

void MainComponent::undoEdit()
{
    if (recorder.isRecording() || closingTake || session.renderRunning()) return;   // a take being written is placed by track index; a render holds the session lock
    const bool reorders = editor.undoReorders();
    if (reorders && dialogOpen) return;   // as moveTrack
    if (editor.undo() && reorders) tracksReordered();
    refreshNow();
}

void MainComponent::redoEdit()
{
    if (recorder.isRecording() || closingTake || session.renderRunning()) return;   // a take being written is placed by track index; a render holds the session lock
    const bool reorders = editor.redoReorders();
    if (reorders && dialogOpen) return;   // as moveTrack
    if (editor.redo() && reorders) tracksReordered();
    refreshNow();
}

// Switches the loop on or off. Turned on with no range yet, the loop covers the first four bars or the whole audio, whichever is longer.
void MainComponent::toggleLoop()
{
    const bool on = ! session.loopOn;
    juce::int64 start = session.loopStart, end = session.loopEnd;
    if (on && end <= start)
    {
        start = 0;
        end = (juce::int64) std::llround (juce::jmax (session.tempo.sampleAtBar (5), (double) session.length()));
    }
    editor.setLoop (start, end, on);
    syncTransport();
    updateTransport();
    arrange.repaint();
}

void MainComponent::toggleMetronome()
{
    editor.setMetronome (! session.metronomeOn);
    syncTransport();   // the callback's copy of the click follows the switch, so a click-only playback stops when it goes off
    updateTransport();
}

// The PUNCH button (F5). Turned on with no range yet, the punch takes the loop's range, or else one bar from the playhead.
void MainComponent::togglePunch()
{
    const bool on = ! session.punchOn;
    juce::int64 start = session.punchStart, end = session.punchEnd;
    if (on && end <= start)
    {
        if (session.loopOn && session.loopEnd > session.loopStart)
        {
            start = session.loopStart;
            end = session.loopEnd;
        }
        else
        {
            start = position();
            const double beat = session.tempo.samplesToBeats ((double) start);
            end = (juce::int64) std::llround (session.tempo.beatsToSamples (beat + session.tempo.beatsPerBarAt (beat)));
        }
    }
    juce::String error;
    if (! editor.setPunch (on, start, end, error))
        showError (error);
    updateTransport();
    arrange.repaint();
}

// I and O (F5): the punch-in or the punch-out at the playhead. The other edge stays where it is when it is still on the right side of the
// playhead; when it is not, it moves one bar away from the playhead on that side.
void MainComponent::setPunchEdge (bool out)
{
    const juce::int64 at = position();
    juce::int64 start = session.punchStart, end = session.punchEnd;
    // a bar away from `from`, in the metre in force at `from` (going back, the metre before it)
    const auto barAfter = [this] (juce::int64 from)
    {
        const double beat = session.tempo.samplesToBeats ((double) from);
        return (juce::int64) std::llround (session.tempo.beatsToSamples (beat + session.tempo.beatsPerBarAt (beat)));
    };
    const auto barBefore = [this] (juce::int64 from)
    {
        const double beat = session.tempo.samplesToBeats ((double) from);
        return (juce::int64) std::llround (session.tempo.beatsToSamples (std::max (0.0, beat - session.tempo.beatsPerBarAt (beat - TempoMap::kBeatEps))));
    };
    if (out)
    {
        end = at;
        if (start >= at) start = barBefore (at);
    }
    else
    {
        start = at;
        if (end <= at) end = barAfter (at);
    }
    juce::String error;
    if (! editor.setPunch (session.punchOn, start, end, error))
        showError (error);
    updateTransport();
    arrange.repaint();
}

// The COUNT-IN button (F5): 0, then 1, then 2 bars of clicks before a take. A preference of the machine: saved with the settings.
void MainComponent::cycleCountIn()
{
    settings.countInBars = (settings.countInBars + 1) % 3;
    settings.saveShared (opts.settingsFile);
    updateTransport();
}

void MainComponent::zoomBy (double factor)
{
    arrange.zoomBy (factor);
}

void MainComponent::removeTrack (int index)
{
    if (refusedByRender()) return;
    // a take on this track's index would land on another track: it is stopped first, which is the user's choice to make
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you remove a track.");
        return;
    }
    if (closingTake)
        return;   // the same while the take's files are being written: it is not placed yet
    if (dialogOpen)
        return;   // a chooser that holds a track's number (export as MIDI, locate audio) must find the same track when it answers
    closeTrackEditors();
    juce::String error;
    if (editor.removeTrack (index, error))
    {
        editor.clearClipboard();   // it remembers the copy's track by number: the tracks after the removed one have moved up
        arrange.clearSelection();
        if (pianoRoll.isVisible())
        {
            pianoRoll.clearTarget();
            pianoRoll.setVisible (false);
            resized();
        }
    }
    else showError (error);
    requestRefresh();
}

void MainComponent::moveTrack (int from, int to)
{
    if (refusedByRender()) return;
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you move a track.");
        return;
    }
    if (closingTake || loadingProject)
        return;   // the take is placed by its track's number, and a project being opened has no tracks to move yet
    if (dialogOpen)
        return;   // as removeTrack: a chooser that holds a track's number must find the same track when it answers
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    if (from == to)
        return;
    automation.forgetTracks();   // an open automation pass ends as its own undo step, before the move's
    closeTrackEditors();
    juce::String error;
    if (editor.moveTrack (from, to, error))
    {
        closePluginPicker();
        arrange.trackMoved (from, to);
        pianoRoll.trackMoved (from, to);
    }
    else showError (error);
    requestRefresh();
}

void MainComponent::duplicateTrack (int index)
{
    if (refusedByRender()) return;
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you duplicate a track.");
        return;
    }
    if (closingTake || loadingProject || dialogOpen)
        return;   // as moveTrack: the tracks after the copy get other numbers
    automation.forgetTracks();   // an open automation pass ends as its own undo step, before the copy's
    closeTrackEditors();
    juce::String error;
    juce::StringArray problems;
    const int last = (int) session.tracks.size();   // the copy is made at the end and moved to its place
    if (const int copy = editor.duplicateTrack (index, {}, error, &problems); copy >= 0)
    {
        closePluginPicker();
        arrange.trackMoved (last, copy);
        pianoRoll.trackMoved (last, copy);
        if (problems.size() > 0) showError (problems.joinIntoString ("\n"));
    }
    else showError (error);
    requestRefresh();
}

// An undo or a redo put the tracks in another order: what holds a track's number lets go of it (the selection and the clipboard already have).
void MainComponent::tracksReordered()
{
    automation.forgetTracks();
    closePluginPicker();
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
}

void MainComponent::closePluginPicker()
{
    if (pickerBox == nullptr) return;
    pickerBox->exitModalState (0);
    pickerBox = nullptr;
}

// editorsClosed: the caller (chooseAndRender) has already closed the tracks' windows on the message thread, so this may run on the progress
// window's worker thread; a direct call (the checks, on the message thread) closes them here.
juce::String MainComponent::renderTo (const juce::File& folder, const std::function<bool (float)>& progress, bool editorsClosed,
                                     RenderOptions options, RenderResult* result)
{
    source.halt();
    if (! editorsClosed)
        closeTrackEditors();
    options.folder = folder;
    RenderResult local;
    juce::String error;
    if (! session.renderStems (options, result != nullptr ? *result : local, error, progress))
        return error.isNotEmpty() ? error : juce::String ("The render failed.");
    return {};
}

void MainComponent::togglePlay()
{
    if (session.renderRunning() || closingTake) return;
    if (recorder.isRecording()) { stopRecording(); return; }
    if (source.playing.load()) { source.playing = false; return; }
    if (session.tracks.empty() || (session.length() <= 0 && ! session.loopOn && ! session.metronomeOn))
    {
        if (notify) notify ("No tracks or audio yet: drop audio files on the window or click Import audio.");
        return;
    }
    syncTransport();
    // at the end of the audio (and not looping), playing starts again from the beginning
    if (! session.loopOn && position() >= endOfPlay()) seek (0);
    session.prepare (false);
    source.playing = true;
}

// , and . : the marker before or after the playhead. With no marker that way nothing moves (and nothing is said).
void MainComponent::jumpToMarker (bool forward)
{
    const juce::int64 at = position();
    bool found = false;
    juce::int64 target = 0;
    {
        const juce::ScopedLock sl (session.lock);
        for (auto& m : session.markers)
        {
            const bool beyond = forward ? m.start > at : m.start < at;
            if (! beyond) continue;
            if (! found || (forward ? m.start < target : m.start > target))
            {
                target = m.start;
                found = true;
            }
        }
    }
    if (found) seek (target);
}

void MainComponent::rewind()
{
    if (closingTake) return;
    seek (session.loopOn && session.loopEnd > session.loopStart ? session.loopStart : 0);
}

// The playhead may be put anywhere from 0; playing stops at the end of the audio (or wraps at the loop's end). While a take runs it stays
// where the take is: the take is a continuous recording from where it began.
void MainComponent::seek (juce::int64 sample)
{
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you move the playhead.");
        return;
    }
    // the lines are not cleared here: a stop's tail may still be rendering from them (the audio thread takes the stop in its next block). The
    // transport clears them at its next start or locate (Source::getNextAudioBlock), so a seek needs no clear of its own.
    source.position = juce::jmax ((juce::int64) 0, sample);
    syncPlayhead();
}

void MainComponent::syncTransport()
{
    const juce::ScopedLock sl (session.lock);
    source.loopOn = session.loopOn;
    source.loopStart = session.loopStart;
    source.loopEnd = session.loopEnd;
    source.metronomeOn = session.metronomeOn;
    source.endOfAudio = session.length() + session.maxLatency();
    source.declickLatency = session.maxLatency();   // the frames a fade in holds at 0 (the delay lines' clear)
}

void MainComponent::filesDropped (const juce::StringArray& files, int, int)
{
    if (refuseWhileBusy()) return;
    // dropped outside the arrangement: a project opens, audio goes on new tracks at the playhead
    if (files.size() == 1 && juce::File (files[0]).hasFileExtension ("olympus"))
        openProjectRequested (juce::File (files[0]));
    else
        importFiles (files, -1, position());
}

// ---- file choosers -----------------------------------------------------------------------------------------------------------
void MainComponent::chooseAndOpen()
{
    if (dialogOpen) return;
    dialogOpen = true;
    chooser = std::make_unique<juce::FileChooser> ("Open a project", juce::File::getSpecialLocation (juce::File::userDocumentsDirectory), "*.olympus");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              const auto file = fc.getResult();
                              if (file == juce::File()) return;
                              juce::MessageManager::callAsync ([safe, file]
                              {
                                  if (safe != nullptr) safe->openInPlace (file);
                              });
                          });
}

void MainComponent::chooseAndImport()
{
    if (refuseWhileBusy()) return;
    const auto at = position();
    if (dialogOpen) return;
    dialogOpen = true;
    const auto start = juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    auto finish = [safe = juce::Component::SafePointer<MainComponent> (this), at] (const juce::StringArray& files)
    {
        if (safe == nullptr) return;
        safe->dialogOpen = false;
        if (! files.isEmpty()) safe->importFiles (files, -1, at);
    };
    if (chooseImportFiles)
    {
        chooseImportFiles (start, std::move (finish));
        return;
    }
    chooser = std::make_unique<juce::FileChooser> ("Import audio", start, kImportWildcard);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::canSelectMultipleItems,
                          [finishCb = std::move (finish)] (const juce::FileChooser& fc)
                          {
                              juce::StringArray files;
                              for (auto& f : fc.getResults()) files.add (f.getFullPathName());
                              finishCb (files);
                          });
}

// The Lib menu's DAWproject import. The chooser answers one file; the import is the MCP server's (SessionImport.h) run on this window's
// editor, so it is one undo step here and the same answers.
void MainComponent::chooseAndImportDawproject()
{
    if (refuseWhileBusy()) return;
    if (recorder.isRecording()) { showError ("Stop the recording before you import a session."); return; }
    dialogOpen = true;
    const auto start = juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    auto finish = [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::StringArray& files)
    {
        if (safe == nullptr) return;
        safe->dialogOpen = false;
        if (! files.isEmpty()) safe->importDawprojectFile (juce::File (files[0]));
    };
    if (chooseDawprojectFile)
    {
        chooseDawprojectFile (start, std::move (finish));
        return;
    }
    chooser = std::make_unique<juce::FileChooser> ("Import a DAWproject or .rpp session", start, "*.dawproject;*.rpp");
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [finishCb = std::move (finish)] (const juce::FileChooser& fc)
                          {
                              juce::StringArray files;
                              for (auto& f : fc.getResults()) files.add (f.getFullPathName());
                              finishCb (files);
                          });
}

void MainComponent::importDawprojectFile (const juce::File& file)
{
    if (refuseWhileBusy()) return;
    if (recorder.isRecording()) { showError ("Stop the recording before you import a session."); return; }
    // the audio goes beside the file, in NAME.import, as import_session puts it when no audio_folder is given
    const auto folder = file.getParentDirectory().getChildFile (file.getFileNameWithoutExtension() + ".import");
    olympus::McpServer tools (session, editor);
    const auto result = olympus::sessionimport::run (session, editor, file, folder, false, [&tools] (const juce::String& tool, const juce::var& args, juce::String& error)
    {
        tools.callTool (tool, args, error);
    });
    refreshNow();
    if (! result.ok)
    {
        showError (result.why + " " + result.fix);
        return;
    }
    if (! notify) return;
    const auto counted = [] (int n, const char* one, const char* many) { return juce::String (n) + " " + (n == 1 ? one : many); };
    juce::String text = "Imported " + counted (result.tracks, "track", "tracks") + ", " + counted (result.clips, "clip", "clips") + " from " + file.getFileName();
    if (! result.skipped.isEmpty())
    {
        juce::StringArray first;
        for (int i = 0; i < juce::jmin (5, result.skipped.size()); ++i) first.add (result.skipped[i]);
        text += "; " + juce::String (result.skipped.size()) + " items not carried over: " + first.joinIntoString (", ");
        if (result.skipped.size() > 5) text += " and " + juce::String (result.skipped.size() - 5) + " more";
    }
    notify (text);
}

void MainComponent::locateMissingAudio (ClipRef ref)
{
    if (refuseWhileBusy()) return;
    dialogOpen = true;
    const auto startDir = session.projectFile != juce::File()
                              ? session.projectFile.getParentDirectory()
                              : juce::File::getSpecialLocation (juce::File::userMusicDirectory);
    chooser = std::make_unique<juce::FileChooser> ("Locate missing audio...", startDir, kAudioWildcard);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [safe = juce::Component::SafePointer<MainComponent> (this), ref] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              const auto chosen = fc.getResult();
                              if (chosen == juce::File()) return;
                              juce::String error;
                              const int warningsBefore = safe->session.warnings.size();
                              if (! safe->editor.relinkClipAudio (ref.track, ref.clip, chosen, error))
                              {
                                  safe->showError (error);
                                  return;
                              }
                              safe->refreshNow();
                              safe->arrange.repaint();
                              safe->showWarningsFrom (warningsBefore);
                          });
}

void MainComponent::showWarningsFrom (int index)
{
    juce::StringArray fresh;
    for (int i = index; i < session.warnings.size(); ++i) fresh.add (session.warnings[i]);
    if (! fresh.isEmpty()) showError (fresh.joinIntoString ("\n"));
}

void MainComponent::rescanMissingAudio()
{
    if (refuseWhileBusy()) return;
    dialogOpen = true;
    const auto parentDir = session.projectFile != juce::File() ? session.projectFile.getParentDirectory().getParentDirectory() : juce::File();
    const auto startDir = parentDir.isDirectory()
                              ? parentDir
                              : (session.projectFile != juce::File()
                                     ? session.projectFile.getParentDirectory()
                                     : juce::File::getSpecialLocation (juce::File::userMusicDirectory));
    chooser = std::make_unique<juce::FileChooser> ("Choose folder to rescan for missing audio", startDir);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              const auto folder = fc.getResult();
                              if (folder == juce::File()) return;
                              juce::String error;
                              const int warningsBefore = safe->session.warnings.size();
                              const int relinked = safe->editor.rescanMissingAudio (folder, error);
                              if (relinked > 0)
                              {
                                  safe->refreshNow();
                                  safe->arrange.repaint();
                                  safe->showWarningsFrom (warningsBefore);
                              }
                              else
                              {
                                  safe->showError (error.isNotEmpty() ? error : "No missing audio files matched in " + folder.getFullPathName() + ".");
                              }
                          });
}

juce::File MainComponent::defaultPluginFolder() const
{
    if (! settings.pluginFolders.isEmpty())
    {
        const juce::File last (settings.pluginFolders[settings.pluginFolders.size() - 1]);
        if (last.isDirectory() && ! Catalog::isForbiddenPluginRoot (last))
            return last;
    }
    const juce::File sysVst3 ("/Library/Audio/Plug-Ins/VST3");
    if (sysVst3.isDirectory())
        return sysVst3;
    const juce::File userVst3 = juce::File::getSpecialLocation (juce::File::userHomeDirectory).getChildFile ("Library/Audio/Plug-Ins/VST3");
    if (userVst3.isDirectory())
        return userVst3;
    return opts.settingsFile.getParentDirectory();
}

bool MainComponent::addPluginFolder (const juce::File& folder)
{
    if (folder == juce::File())
        return false;
    if (Catalog::isForbiddenPluginRoot (folder))
    {
        showError ("Choose a specific plugin folder (such as a VST3 or build folder), not your home or a protected folder.");
        return false;
    }
    settings.pluginFolders.addIfNotAlreadyThere (folder.getFullPathName());
    settings.saveShared (opts.settingsFile);
    scanPlugins (false, false);
    return true;
}

void MainComponent::chooseFolder()
{
    if (dialogOpen) return;
    dialogOpen = true;
    chooser = std::make_unique<juce::FileChooser> ("The folder with the built plugins (.vst3), or the repository's plugins folder", defaultPluginFolder());
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [safe = juce::Component::SafePointer<MainComponent> (this)] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              safe->addPluginFolder (fc.getResult());
                          });
}

// The render dialog's default: bit depth and mix only, the choice remembered in settings.xml. Modal, so the caller gets the answer at once.
bool MainComponent::askRenderDialog (RenderOptions& options)
{
    juce::ToggleButton mixOnly ("Mix only (no stems)");   // before the box: the box does not own it
    juce::AlertWindow box ("Render the stems", "The mix is the sum of every audible track, with the master gain. Stems are one file per track.",
                           juce::AlertWindow::NoIcon);
    box.addComboBox ("bits", { "32-bit float", "24-bit", "16-bit" }, "Bit depth:");
    box.getComboBoxComponent ("bits")->setSelectedItemIndex (options.bits == 16 ? 2 : options.bits == 24 ? 1 : 0, juce::dontSendNotification);
    mixOnly.setSize (360, 24);   // the box lays it out by the size it has
    mixOnly.setToggleState (! options.writeStems, juce::dontSendNotification);
    box.addCustomComponent (&mixOnly);
    box.addButton ("Render", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box.addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    if (box.runModalLoop() != 1)
        return false;
    const int index = box.getComboBoxComponent ("bits")->getSelectedItemIndex();
    options.bits = index == 2 ? 16 : index == 1 ? 24 : 32;
    options.writeStems = ! mixOnly.getToggleState();
    options.writeMix = true;
    return true;
}

bool MainComponent::askExportDialog (RenderOptions& options, bool& exportMidi)
{
    exportMidi = false;
    juce::ToggleButton stemsToo ("Also the stems, in a folder \"stems\"");   // before the box: the box does not own it
    juce::AlertWindow box ("Export final audio",
                           "Writes the final mix (mix.wav) with the master gain, or one file per range. The monitor/headphone chain is never rendered. A profile of your own sets everything but the range.",
                           juce::AlertWindow::NoIcon);
    box.addComboBox ("bits", { "32-bit float", "24-bit", "16-bit" }, "Bit depth (a profile sets its own):");
    box.getComboBoxComponent ("bits")->setSelectedItemIndex (options.bits == 16 ? 2 : options.bits == 24 ? 1 : 0, juce::dontSendNotification);
    settings.refreshShared (opts.settingsFile);   // the MCP server keeps its profiles there too
    juce::StringArray profileLabels { "Plain mix, no level change", "Streaming, -14 LUFS, 24-bit", "CD, 16-bit with dither", "Master, 24-bit" };
    juce::StringArray profileIds { "plain", "streaming", "cd_16", "master_24" };
    for (const auto& p : settings.exportProfiles) { profileLabels.add ("Yours: " + p.name); profileIds.add (p.name); }
    box.addComboBox ("profile", profileLabels, "Profile:");
    box.getComboBoxComponent ("profile")->setSelectedItemIndex (juce::jmax (0, profileIds.indexOf (settings.exportProfile)), juce::dontSendNotification);
    box.addComboBox ("format", { "WAV", "FLAC (16 or 24-bit)", "AIFF (16 or 24-bit)" }, "File format:");
    box.getComboBoxComponent ("format")->setSelectedItemIndex (settings.exportFormat == "flac" ? 1 : settings.exportFormat == "aiff" ? 2 : 0, juce::dontSendNotification);
    box.addComboBox ("lufs", { "As it is", "-14 LUFS (streaming)", "-16 LUFS", "-23 LUFS (broadcast)" }, "Loudness target (stops at -1 dBTP):");
    box.getComboBoxComponent ("lufs")->setSelectedItemIndex (settings.exportLufs == -14.0 ? 1 : settings.exportLufs == -16.0 ? 2 : settings.exportLufs == -23.0 ? 3 : 0, juce::dontSendNotification);
    box.addComboBox ("range", { "Whole mix", "Loop range (loop.wav)", "Each marker section (one file per marker)" }, "Range:");
    box.getComboBoxComponent ("range")->setSelectedItemIndex (settings.exportRange == "loop" ? 1 : settings.exportRange == "markers" ? 2 : 0, juce::dontSendNotification);
    box.addTextBlock ("Mono averages left and right into one channel.");
    box.addComboBox ("channels", { "Stereo", "Mono" }, "Channels:");
    box.getComboBoxComponent ("channels")->setSelectedItemIndex (settings.exportMono ? 1 : 0, juce::dontSendNotification);
    juce::StringArray rates { "The project's" };
    for (const int r : kExportRates) rates.add (juce::String (r / 1000.0, 1) + " kHz");
    box.addComboBox ("rate", rates, "Sample rate:");
    int rateIndex = 0;
    for (int i = 0; i < juce::numElementsInArray (kExportRates); ++i)
        if (kExportRates[i] == settings.exportRate) rateIndex = i + 1;
    box.getComboBoxComponent ("rate")->setSelectedItemIndex (rateIndex, juce::dontSendNotification);
    stemsToo.setSize (360, 24);
    stemsToo.setToggleState (settings.exportStems, juce::dontSendNotification);
    box.addCustomComponent (&stemsToo);
    box.addTextEditor ("keep", {}, "Keep these choices as a profile named (optional):");
    box.addButton ("Export", 1, juce::KeyPress (juce::KeyPress::returnKey));
    box.addButton ("Export all MIDI...", 2);
    box.addButton ("Cancel", 0, juce::KeyPress (juce::KeyPress::escapeKey));
    const int answer = box.runModalLoop();
    if (answer == 2)
    {
        exportMidi = true;
        return false;
    }
    if (answer != 1)
        return false;
    const int index = box.getComboBoxComponent ("bits")->getSelectedItemIndex();
    options.bits = index == 2 ? 16 : index == 1 ? 24 : 32;
    settings.exportProfile = profileIds[box.getComboBoxComponent ("profile")->getSelectedItemIndex()];
    const int rate = box.getComboBoxComponent ("rate")->getSelectedItemIndex();
    settings.exportRate = rate > 0 ? kExportRates[rate - 1] : 0;
    settings.exportStems = stemsToo.getToggleState();
    const int format = box.getComboBoxComponent ("format")->getSelectedItemIndex();
    settings.exportFormat = format == 1 ? "flac" : format == 2 ? "aiff" : "wav";
    settings.exportMono = box.getComboBoxComponent ("channels")->getSelectedItemIndex() == 1;
    const int lufs = box.getComboBoxComponent ("lufs")->getSelectedItemIndex();
    settings.exportLufs = lufs == 1 ? -14.0 : lufs == 2 ? -16.0 : lufs == 3 ? -23.0 : 0.0;
    const int range = box.getComboBoxComponent ("range")->getSelectedItemIndex();
    settings.exportRange = range == 1 ? "loop" : range == 2 ? "markers" : "whole";
    options.writeStems = false;
    options.writeMix = true;
    if (const auto name = box.getTextEditorContents ("keep").trim(); name.isNotEmpty())
        return keepExportProfile (name, options.bits);
    return true;
}

// The Export dialog's choices as the options of an export (`bits`: the dialog's depth, which only a plain mix uses).
exportmix::Options MainComponent::exportChoices (int bits) const
{
    exportmix::Options o;
    if (const auto* saved = findSaved (settings.exportProfiles, settings.exportProfile))
    {
        exportmix::applySaved (*saved, o);
        return o;
    }
    const bool plainLevel = settings.exportProfile == "plain";
    o.profile = plainLevel ? juce::String ("float") : settings.exportProfile;
    // a plain mix keeps the dialog's bit depth; FLAC and AIFF hold 16 or 24 bits, so 32 becomes 24
    if (plainLevel)
        o.bits = (settings.exportFormat != "wav" && bits == 32) ? 24 : bits;
    o.format = settings.exportFormat;
    o.channels = settings.exportMono ? 1 : 2;
    o.sampleRate = settings.exportRate;
    o.stems = settings.exportStems;
    if (settings.exportLufs != 0.0)
    {
        o.normalise = (int) exportmix::Normalise::Loudness;
        o.target = settings.exportLufs;
    }
    return o;
}

// Keeps the dialog's choices under `name` and chooses that profile. False, with the reason shown, when it cannot.
bool MainComponent::keepExportProfile (const juce::String& name, int bits)
{
    SavedExportProfile saved;
    juce::String error;
    if (exportmix::toSaved (name, exportChoices (bits), saved, error))
        settings.saveShared (opts.settingsFile, [&] (Settings& s)
        {
            if (exportmix::keepSaved (s.exportProfiles, saved, error)) s.exportProfile = saved.name;
        });
    if (error.isNotEmpty()) showError (error);
    return error.isEmpty();
}

void MainComponent::runRenderJob (const juce::File& folder, RenderOptions choice, const juce::String& title)
{
    if (folder == juce::File())
        return;
    // the message thread stops the transport, closes the tracks' plugin windows and prepares plugins for offline
    // rendering before the worker starts: a window or prepare call is never run on the worker
    source.halt();
    automation.stop(); // an open pass ends here: its lanes play again, so the render takes their automation
    closeTrackEditors();
    session.prepare (true);
    struct RestoreRealtime { Session& s; ~RestoreRealtime() { s.prepare (false); } } restoreRealtime { session };
    if (chooseRenderFolder)
    {
        RenderResult result;
        const auto error = renderTo (folder, {}, true, choice, &result);
        finishRender (folder, result, error);
        return;
    }
    struct Job : juce::ThreadWithProgressWindow
    {
        Job (MainComponent& m, juce::File f, RenderOptions o, const juce::String& t)
            : juce::ThreadWithProgressWindow (t, true, true), owner (m), folder (std::move (f)), options (o) {}
        void run() override
        {
            error = owner.renderTo (folder, [this] (float p) { setProgress ((double) p); return ! threadShouldExit(); }, true, options, &result);
        }
        MainComponent& owner;
        juce::File folder;
        RenderOptions options;
        RenderResult result;
        juce::String error;
    } job (*this, folder, choice, title);
    job.runThread();
    finishRender (folder, job.result, job.error);
}

void MainComponent::launchRenderChooser (const juce::String& chooserTitle, const juce::String& progressTitle, const juce::File& start, RenderOptions choice,
                                         std::function<void (const juce::File&)> run)
{
    if (dialogOpen) return;
    dialogOpen = true;
    auto finish = [safe = juce::Component::SafePointer<MainComponent> (this), choice, progressTitle, run] (const juce::File& folder)
    {
        if (safe == nullptr) return;
        struct BusyReset
        {
            juce::Component::SafePointer<MainComponent> s;
            ~BusyReset() { if (s != nullptr) s->dialogOpen = false; }
        } reset { safe };
        if (run)
            run (folder);
        else
            safe->runRenderJob (folder, choice, progressTitle);
    };
    if (chooseRenderFolder)
    {
        chooseRenderFolder (chooserTitle, start, std::move (finish));
        return;
    }
    chooser = std::make_unique<juce::FileChooser> (chooserTitle, start);
    chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                          [finishCb = std::move (finish)] (const juce::FileChooser& fc)
                          {
                              finishCb (fc.getResult());
                          });
}

void MainComponent::chooseAndRender()
{
    if (refuseWhileBusy()) return;
    if (session.tracks.empty()) { showError ("There are no tracks to render."); return; }
    if (recorder.isRecording()) { showError ("Stop the recording before you render the stems."); return; }
    RenderOptions choice;
    choice.bits = settings.renderBits;
    choice.writeStems = settings.renderStems;
    bool chosen = true;
    {
        const DialogBusy busy (dialogOpen);
        chosen = chooseRenderOptions ? chooseRenderOptions (choice) : askRenderDialog (choice);
    }
    if (! chosen)
        return;
    settings.renderBits = choice.bits;
    settings.renderStems = choice.writeStems;
    settings.saveShared (opts.settingsFile);
    const auto start = session.projectFile != juce::File() ? session.projectFile.getParentDirectory().getChildFile (session.name + " stems") : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    launchRenderChooser ("Render the stems into this folder", "Rendering the stems", start, choice);
}

void MainComponent::chooseAndExport()
{
    if (refuseWhileBusy()) return;
    if (session.tracks.empty()) { showError ("There are no tracks to export."); return; }
    if (recorder.isRecording()) { showError ("Stop the recording before you export the mix."); return; }
    RenderOptions choice;
    choice.bits = settings.renderBits;
    choice.writeStems = false;
    choice.writeMix = true;
    bool chosen = true;
    bool exportMidi = false;
    {
        const DialogBusy busy (dialogOpen);
        chosen = chooseRenderOptions ? chooseRenderOptions (choice) : askExportDialog (choice, exportMidi);
    }
    if (exportMidi)
    {
        chooseAndExportMidi (-1, -1);
        return;
    }
    if (! chosen)
        return;
    choice.writeStems = false;
    choice.writeMix = true;
    settings.renderBits = choice.bits;
    settings.saveShared (opts.settingsFile);
    // a range that cannot be written is refused before the folder is asked for
    if (settings.exportRange != "whole")
    {
        std::vector<exportmix::Options::Range> ranges;
        juce::String rangeError;
        if (! exportmix::rangesFor (session, settings.exportRange, ranges, rangeError)) { showError (rangeError); return; }
    }
    const auto start = session.projectFile != juce::File() ? session.projectFile.getParentDirectory() : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    // a plain WAV mix keeps the old path (the render's own bytes); a profile, FLAC, AIFF, mono, a rate, stems or a range goes through exportmix::run
    const bool plain = settings.exportRange == "whole" && settings.exportProfile == "plain" && settings.exportFormat == "wav" && ! settings.exportMono && settings.exportLufs == 0.0
                       && settings.exportRate == 0 && ! settings.exportStems;
    if (plain)
    {
        launchRenderChooser ("Export final audio into this folder", "Exporting final audio", start, choice);
        return;
    }
    launchRenderChooser ("Export final audio into this folder", "Exporting final audio", start, choice,
                         [safe = juce::Component::SafePointer<MainComponent> (this), bits = choice.bits, range = settings.exportRange] (const juce::File& folder)
                         {
                             if (safe != nullptr) safe->runProfiledExport (folder, bits, range);
                         });
}

void MainComponent::runProfiledExport (const juce::File& folder, int bits, const juce::String& range)
{
    if (folder == juce::File())
        return;
    std::vector<exportmix::Options::Range> ranges;
    juce::String rangeError;
    if (range != "whole" && ! exportmix::rangesFor (session, range, ranges, rangeError))
    {
        showError (rangeError);
        return;
    }
    source.halt();
    automation.stop();
    closeTrackEditors();
    session.prepare (true);
    struct RestoreRealtime { Session& s; ~RestoreRealtime() { s.prepare (false); } } restoreRealtime { session };
    auto o = exportChoices (bits);
    o.folder = folder;
    o.ranges = ranges;
    exportmix::Result result;
    juce::String error;
    bool ok = false;
    if (chooseRenderFolder || shouldCancelForTest) // the checks: no progress window; the cancel seam is asked at each step
        ok = exportmix::run (session, o, result, error, [this] (float) { return ! (shouldCancelForTest && shouldCancelForTest()); });
    else
    {
    struct Job : juce::ThreadWithProgressWindow
    {
        Job (MainComponent& m, exportmix::Options opts) : juce::ThreadWithProgressWindow ("Exporting final audio", true, true), owner (m), options (std::move (opts)) {}
        void run() override
        {
            ok = exportmix::run (owner.session, options, result, error, [this] (float p) { setProgress ((double) p); return ! threadShouldExit() && ! (owner.shouldCancelForTest && owner.shouldCancelForTest()); });
        }
        MainComponent& owner;
        exportmix::Options options;
        exportmix::Result result;
        juce::String error;
        bool ok = false;
    } job (*this, o);
    job.runThread();
    result = job.result;
    error = job.error;
    ok = job.ok;
    }
    if (result.stopped)
        return;
    if (! ok)
    {
        showError (error);
        return;
    }
    if (notify && ! result.items.empty())
    {
        const auto& item = result.items.front();
        if (o.ranges.empty())
            notify ("Exported " + juce::File (item.file).getFileName() + " into " + folder.getFullPathName()
                    + juce::String::formatted (": %.1f LUFS, true peak %.1f dBTP", item.measured.integratedLufs, item.measured.truePeakDb));
        else
            notify ("Exported " + juce::String ((int) result.items.size()) + (result.items.size() == 1 ? " file" : " files") + " into " + folder.getFullPathName()
                    + ", the first " + juce::File (item.file).getFileName()
                    + juce::String::formatted (" at %.1f LUFS, true peak %.1f dBTP", item.measured.integratedLufs, item.measured.truePeakDb));
    }
    if (reveal)
        reveal (folder);
}

// The LUFS button: exportmix::run renders the whole mix as float into a temporary folder, measures it there, and the folder is deleted.
// Nothing in the project is touched (no undo step, not dirty); a cancel is quiet, as a render's is.
void MainComponent::measureLoudness()
{
    if (refuseWhileBusy()) return;
    if (session.tracks.empty()) { showError ("There are no tracks to measure."); return; }
    if (recorder.isRecording()) { showError ("Stop the recording before you measure the loudness."); return; }
    source.halt();
    automation.stop();
    closeTrackEditors();
    session.prepare (true);
    struct RestoreRealtime { Session& s; ~RestoreRealtime() { s.prepare (false); } } restoreRealtime { session };
    const auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-loudness-" + juce::Uuid().toString());
    struct DeleteFolder { juce::File dir; ~DeleteFolder() { dir.deleteRecursively(); } } deleteFolder { folder };
    exportmix::Options o;
    o.folder = folder;
    o.profile = "float";
    exportmix::Result result;
    juce::String error;
    bool ok = false;
    if (chooseRenderFolder || shouldCancelForTest) // the checks: no progress window; the cancel seam is asked at each step
        ok = exportmix::run (session, o, result, error, [this] (float) { return ! (shouldCancelForTest && shouldCancelForTest()); });
    else
    {
    struct Job : juce::ThreadWithProgressWindow
    {
        Job (MainComponent& m, exportmix::Options opts) : juce::ThreadWithProgressWindow ("Measuring the loudness", true, true), owner (m), options (std::move (opts)) {}
        void run() override
        {
            ok = exportmix::run (owner.session, options, result, error, [this] (float p) { setProgress ((double) p); return ! threadShouldExit() && ! (owner.shouldCancelForTest && owner.shouldCancelForTest()); });
        }
        MainComponent& owner;
        exportmix::Options options;
        exportmix::Result result;
        juce::String error;
        bool ok = false;
    } job (*this, o);
    job.runThread();
    result = job.result;
    error = job.error;
    ok = job.ok;
    }
    if (result.stopped)
        return;
    if (! ok)
    {
        showError (error);
        return;
    }
    if (notify && ! result.items.empty())
    {
        const auto& m = result.items.front().measured;
        notify (juce::String::formatted ("Mix loudness: %.1f LUFS integrated, true peak %.1f dBTP", m.integratedLufs, m.truePeakDb));
    }
}

// Standard MIDI File export: the chooser names the file after the clip or track, then Editor::exportMidi writes it (not an undo step).
void MainComponent::chooseAndExportMidi (int track, int clip)
{
    if (dialogOpen) return;
    juce::String name = "Olympus MIDI";
    {
        const juce::ScopedLock sl (session.lock);
        if (juce::isPositiveAndBelow (track, (int) session.tracks.size()))
        {
            const auto& t = *session.tracks[(size_t) track];
            name = t.name;
            if (clip >= 0 && juce::isPositiveAndBelow (clip, (int) t.midiClips.size()) && t.midiClips[(size_t) clip].name.isNotEmpty())
                name = t.midiClips[(size_t) clip].name;
        }
    }
    const auto start = session.projectFile != juce::File() ? session.projectFile.getParentDirectory() : juce::File::getSpecialLocation (juce::File::userDocumentsDirectory);
    dialogOpen = true;
    chooser = std::make_unique<juce::FileChooser> (clip >= 0 ? "Export MIDI clip" : track >= 0 ? "Export track as MIDI" : "Export all MIDI",
                                                   start.getChildFile (juce::File::createLegalFileName (name) + ".mid"), "*.mid;*.midi");
    chooser->launchAsync (juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles | juce::FileBrowserComponent::warnAboutOverwriting,
                          [safe = juce::Component::SafePointer<MainComponent> (this), track, clip] (const juce::FileChooser& fc)
                          {
                              if (safe == nullptr) return;
                              safe->dialogOpen = false;
                              if (fc.getResult() != juce::File()) safe->exportMidiTo (fc.getResult(), track, clip);
                          });
}

bool MainComponent::exportMidiTo (const juce::File& chosen, int track, int clip)
{
    const auto file = withMidiExtension (chosen);
    // the chooser asked about the name as it was typed, not about the one with the extension added
    if (file != chosen && file.existsAsFile())
    {
        const DialogBusy busy (dialogOpen);
        if (! askReplace || ! askReplace (file.getFileName() + " already exists. Replace it?")) return false;
    }
    juce::String error;
    if (editor.exportMidi (file, track, clip, error)) return true;
    showError (error);
    return false;
}

// After a render: a cancel is quiet (its files are gone); a failure is shown; a success names the folder and the files and reveals it.
void MainComponent::finishRender (const juce::File& folder, const RenderResult& result, const juce::String& error)
{
    if (result.stopped)
        return;
    if (error.isNotEmpty())
    {
        showError (error);
        return;
    }
    const int stems = (int) result.stems.size();
    juce::String what;
    if (stems > 0)
        what = juce::String (stems) + (stems == 1 ? " stem" : " stems");
    if (! result.mixFile.isEmpty())
        what = what.isEmpty() ? juce::String ("mix.wav") : what + " and mix.wav";
    if (notify)
        notify ("Rendered " + what + " into " + folder.getFullPathName());
    if (reveal)
        reveal (folder);
}

// ---- plugins and tracks ------------------------------------------------------------------------------------------------------
void MainComponent::showPluginsMenu()
{
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    menu.addSectionHeader ("Found: " + juce::String (session.catalog.names().size()) + " plugins");
    for (auto& n : session.catalog.names()) menu.addItem (n, false, false, nullptr);
    menu.addSeparator();
    menu.addItem ("Suite plugins only", true, settings.scanSuiteOnly, [safe]
    {
        if (safe == nullptr) return;
        safe->settings.scanSuiteOnly = ! safe->settings.scanSuiteOnly;
        safe->session.catalog.setSuiteOnly (safe->settings.scanSuiteOnly);
        safe->settings.saveShared (safe->opts.settingsFile);
        safe->requestRefresh();
    });
    menu.addItem ("Run tracks in parallel", true, settings.parallelTracks, [safe] { if (safe != nullptr) safe->setParallelTracks (! safe->settings.parallelTracks); });
    menu.addItem ("Look in a folder...", [safe] { if (safe != nullptr) safe->chooseFolder(); });
    menu.addItem ("Rescan plugins", [safe] { if (safe != nullptr) { safe->scanPlugins (true); safe->requestRefresh(); } });
    if (! session.catalog.blacklisted().isEmpty())
        menu.addItem ("Forget blacklisted plugins", [safe] { if (safe != nullptr) { safe->session.catalog.clearBlacklist(); safe->scanPlugins (true); safe->requestRefresh(); } });
    if (monitorChainSkipped())
        menu.addItem ("Load saved monitor chain", [safe] { if (safe != nullptr) { safe->loadSkippedMonitorChain(); safe->requestRefresh(); } });
    if (! settings.pluginFolders.isEmpty())
    {
        menu.addSeparator();
        menu.addSectionHeader ("Folders");
        for (auto& f : settings.pluginFolders)
            menu.addItem ("Forget " + juce::File (f).getFileName(), [safe, f]
            {
                if (safe == nullptr) return;
                safe->settings.pluginFolders.removeString (f);
                safe->settings.saveShared (safe->opts.settingsFile);
                safe->scanPlugins();
            });
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&pluginsButton));
}

void MainComponent::setParallelTracks (bool on)
{
    if (refusedByRender()) return;   // the switch takes the session's lock, which a render holds
    settings.saveShared (opts.settingsFile, [on] (Settings& s) { s.parallelTracks = on; });
    session.setParallelTracks (on);
    requestRefresh();
}

void MainComponent::copyChain (int from, int to)
{
    if (refusedByRender()) return;
    if (recorder.isRecording())
    {
        showError ("Stop the recording before you copy a track's plugins.");
        return;
    }
    closeTrackEditors();
    juce::String error;
    juce::StringArray dropped;
    if (! editor.copyChain (from, { to }, error, &dropped)) showError (error);
    else if (! dropped.isEmpty()) showError (dropped.joinIntoString ("\n"));
    updateTitle();
    requestRefresh();
}

void MainComponent::choosePoint (int track, int slotIndex, bool postFader)
{
    if (refusedByRender()) return;
    juce::String error;
    if (! editor.setPluginPoint (track, slotIndex, postFader, error)) showError (error);
    updateTitle();
    requestRefresh();
}

// Only a track has an insert point: the master's and the monitor's chains have no fader inside them.
void MainComponent::addPointItem (juce::PopupMenu& menu, int track, int slotIndex, bool postFader)
{
    if (track < 0) return;
    menu.addItem ("After the fader", true, postFader, [safe = juce::Component::SafePointer<MainComponent> (this), track, slotIndex, postFader]
    {
        if (safe != nullptr) safe->choosePoint (track, slotIndex, ! postFader);
    });
}

void MainComponent::markDirty()
{
    session.dirty = true;
    updateTitle();
}

void MainComponent::chooseWet (int track, int slotIndex, float wet)
{
    juce::String error;
    if (! editor.setPluginWet (track, slotIndex, wet, error))
    {
        showError (error);
        return;
    }
    if (track == -1)
    {
        saveMonitorChain();
        refreshMonitorStrip();
    }
    else
    {
        updateTitle();
        requestRefresh();
    }
}

void MainComponent::addWetDryMenu (juce::PopupMenu& menu, int track, int slotIndex, float currentWet)
{
    juce::PopupMenu wetMenu;
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    static constexpr float kWetPresets[] = { 1.0f, 0.75f, 0.50f, 0.25f, 0.10f, 0.0f };
    for (const float w : kWetPresets)
    {
        const int pct = juce::roundToInt (w * 100.0f);
        const bool ticked = std::abs (currentWet - w) <= 0.01f;
        wetMenu.addItem (juce::String (pct) + "%", true, ticked, [safe, track, slotIndex, w]
        {
            if (safe != nullptr)
                safe->chooseWet (track, slotIndex, w);
        });
    }
    menu.addSubMenu ("Wet / Dry", wetMenu);
}

void MainComponent::addSidechainMenu (juce::PopupMenu& menu, int track, int slotIndex, int currentSource)
{
    if (track < 0)
        return;
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu scMenu;
    scMenu.addItem ("None", true, currentSource == -1, [safe, track, slotIndex]
    {
        if (safe == nullptr) return;
        juce::String error;
        if (! safe->editor.setSlotSidechain (track, slotIndex, -1, error))
            safe->showError (error);
        safe->requestRefresh();
    });
    const int n = (int) session.tracks.size();
    for (int src = 0; src < n; ++src)
    {
        if (src == track) continue;
        juce::String scErr;
        const bool allowed = session.checkSidechainRoute (track, slotIndex, src, scErr);   // greyed out for a plugin with no sidechain input
        const auto label = "Track " + juce::String (src + 1) + ": " + session.tracks[(size_t) src]->name
                           + (session.tracks[(size_t) src]->isBus() ? " (Bus)" : "");
        scMenu.addItem (label, allowed, currentSource == src, [safe, track, slotIndex, src]
        {
            if (safe == nullptr) return;
            juce::String error;
            if (! safe->editor.setSlotSidechain (track, slotIndex, src, error))
                safe->showError (error);
            safe->requestRefresh();
        });
    }
    menu.addSubMenu ("Sidechain", scMenu);
}

void MainComponent::openPluginPicker (juce::Rectangle<int> anchor, std::function<void (const juce::String&)> onPick)
{
    openPluginPicker (anchor, PluginPicker::FilterMode::All, std::move (onPick));
}

void MainComponent::openPluginPicker (juce::Rectangle<int> anchor, PluginPicker::FilterMode filter, std::function<void (const juce::String&)> onPick)
{
    if (PluginPicker::entriesFromCatalog (session.catalog, filter).empty())
    {
        juce::PopupMenu emptyMenu;
        emptyMenu.addItem (filter == PluginPicker::FilterMode::Instruments
                               ? "No instrument plugin found: use PLUGINS"
                               : "No plugin found: use PLUGINS",
                           false, false, nullptr);
        emptyMenu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (localAreaToGlobal (anchor)));
        return;
    }
    closePluginPicker();
    auto picker = std::make_unique<PluginPicker> (session.catalog, filter, std::move (onPick));
    auto& box = juce::CallOutBox::launchAsynchronously (std::move (picker), anchor, this);
    pickerBox = &box;
}

void MainComponent::showAddPluginMenu (int track)
{
    if (! juce::isPositiveAndBelow (track, (int) session.tracks.size())) return;
    if (session.tracks[(size_t) track]->frozen)
    {
        showError ("Unfreeze track to edit plugins.");
        return;
    }
    if (session.catalog.names().isEmpty())
    {
        juce::PopupMenu menu;
        menu.addItem ("No plugin found: use PLUGINS", false, false, nullptr);
        menu.showMenuAsync (juce::PopupMenu::Options());
        return;
    }
    const auto pos = getMouseXYRelative();
    const auto anchor = getLocalBounds().contains (pos)
                        ? juce::Rectangle<int> (pos.x, pos.y, 1, 1)
                        : juce::Rectangle<int> (arrange.getX() + 120, arrange.getY() + 40, 1, 1);
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    openPluginPicker (anchor, [safe, track] (const juce::String& n)
    {
        if (safe == nullptr) return;
        if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size())) return;
        juce::String error;
        if (! safe->editor.addPlugin (track, n, -1, error)) safe->showError (error);
        safe->requestRefresh();
    });
}

// The FX menu of a track: one submenu per plugin (its first item opens the plugin's window, then bypass, wet/dry, sidechain, move and remove), Add plugin, Output, Aux Sends, and Freeze/Unfreeze track.
void MainComponent::showTrackMenu (int track)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    bool frozen = false;
    bool isBus = false;
    bool isMidi = false;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()))
            return;
        const auto& trk = *session.tracks[(size_t) track];
        frozen = trk.frozen;
        isBus = trk.isBus();
        isMidi = trk.isMidi;
        const auto& chain = trk.chain;
        const int count = (int) chain.size();

        if (count == 0)
            menu.addItem ("No plugins on this track yet", false, false, nullptr);
        for (int s = 0; s < count; ++s)
        {
            const bool missing = chain[(size_t) s]->instance == nullptr;
            const bool bypassed = chain[(size_t) s]->bypass;
            const float wet = chain[(size_t) s]->wet;
            const bool hasSidechain = ! missing && chain[(size_t) s]->instance->getTotalNumInputChannels() > 2;
            const int scTrack = chain[(size_t) s]->sidechainTrack;
            juce::PopupMenu sub;
            sub.addItem ("Open", ! missing && ! frozen, false, [safe, track, s] { if (safe != nullptr) safe->openEditor (track, s); });
            sub.addItem ("Controllers (Generic UI)...", ! missing && ! frozen, false, [safe, track, s] { if (safe != nullptr) safe->openEditor (track, s, true); });
            sub.addItem (bypassed ? "Switch on" : "Bypass", ! frozen, false, [safe, track, s, bypassed]
            {
                if (safe == nullptr) return;
                juce::String error;
                if (! safe->editor.bypassPlugin (track, s, ! bypassed, error)) safe->showError (error);
                safe->requestRefresh();
            });
            if (! frozen)
            {
                addWetDryMenu (sub, track, s, wet);
                addPointItem (sub, track, s, chain[(size_t) s]->postFader);
            }
            if (! frozen && hasSidechain)
                addSidechainMenu (sub, track, s, scTrack);
            sub.addItem ("Move earlier", ! frozen && s > 0, false, [safe, track, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.movePlugin (track, s, s - 1, e);
                safe->requestRefresh();
            });
            sub.addItem ("Move later", ! frozen && s < count - 1, false, [safe, track, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.movePlugin (track, s, s + 1, e);
                safe->requestRefresh();
            });
            sub.addSeparator();
            sub.addItem ("Remove", ! frozen, false, [safe, track, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String error;
                if (! safe->editor.removePlugin (track, s, error)) safe->showError (error);
                safe->requestRefresh();
            });
            menu.addSubMenu (chain[(size_t) s]->plugin + (missing ? "  (not installed)" : bypassed ? "  (bypassed)" : "") + slotWetSuffix (wet) + (chain[(size_t) s]->postFader ? "  (after the fader)" : ""), sub);
        }
        menu.addSeparator();
        menu.addItem ("Add plugin...", ! frozen, false, [safe, track] { if (safe != nullptr) safe->showAddPluginMenu (track); });
        if (frozen)
            menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);

        // Output routing submenu (Master or any non-self Bus track)
        juce::PopupMenu outMenu;
        outMenu.addItem ("Master", true, trk.outputTrack == -1, [safe, track]
        {
            if (safe == nullptr) return;
            juce::String error;
            if (! safe->editor.setTrackOutput (track, -1, error)) safe->showError (error);
            safe->requestRefresh();
        });
        for (int b = 0; b < (int) session.tracks.size(); ++b)
        {
            if (b == track || ! session.tracks[(size_t) b]->isBus())
                continue;
            const auto busLabel = "Track " + juce::String (b + 1) + ": " + session.tracks[(size_t) b]->name;
            outMenu.addItem (busLabel, true, trk.outputTrack == b, [safe, track, b]
            {
                if (safe == nullptr) return;
                juce::String error;
                if (! safe->editor.setTrackOutput (track, b, error)) safe->showError (error);
                safe->requestRefresh();
            });
        }
        menu.addSeparator();
        menu.addSubMenu ("Output", outMenu);

        // Aux Sends submenu
        juce::PopupMenu sendsMenu;
        bool anyBus = false;
        for (int b = 0; b < (int) session.tracks.size(); ++b)
        {
            if (b == track || ! session.tracks[(size_t) b]->isBus())
                continue;
            anyBus = true;
            int sendIdx = -1;
            AuxSend cur;
            for (int si = 0; si < (int) trk.sends.size(); ++si)
            {
                if (trk.sends[(size_t) si].targetTrack == b)
                {
                    sendIdx = si;
                    cur = trk.sends[(size_t) si];
                    break;
                }
            }
            juce::PopupMenu busMenu;
            if (sendIdx < 0)
            {
                for (float db : { 0.0f, -6.0f, -12.0f })
                {
                    busMenu.addItem ("Send at " + juce::String (juce::roundToInt (db)) + " dB", true, false, [safe, track, b, db]
                    {
                        if (safe == nullptr) return;
                        juce::String error;
                        if (! safe->editor.setTrackSend (track, b, db, false, false, error)) safe->showError (error);
                        safe->requestRefresh();
                    });
                }
            }
            else
            {
                for (float db : { 0.0f, -6.0f, -12.0f })
                {
                    const bool ticked = std::abs (cur.levelDb - db) < 0.05f;
                    busMenu.addItem (juce::String (juce::roundToInt (db)) + " dB", true, ticked, [safe, track, b, db, pre = cur.preFader, mute = cur.mute]
                    {
                        if (safe == nullptr) return;
                        juce::String error;
                        if (! safe->editor.setTrackSend (track, b, db, pre, mute, error)) safe->showError (error);
                        safe->requestRefresh();
                    });
                }
                busMenu.addSeparator();
                busMenu.addItem ("Pre-fader", true, cur.preFader, [safe, track, b, lvl = cur.levelDb, pre = cur.preFader, mute = cur.mute]
                {
                    if (safe == nullptr) return;
                    juce::String error;
                    if (! safe->editor.setTrackSend (track, b, lvl, ! pre, mute, error)) safe->showError (error);
                    safe->requestRefresh();
                });
                busMenu.addItem ("Mute", true, cur.mute, [safe, track, b, lvl = cur.levelDb, pre = cur.preFader, mute = cur.mute]
                {
                    if (safe == nullptr) return;
                    juce::String error;
                    if (! safe->editor.setTrackSend (track, b, lvl, pre, ! mute, error)) safe->showError (error);
                    safe->requestRefresh();
                });
                busMenu.addSeparator();
                busMenu.addItem ("Remove", true, false, [safe, track, sendIdx]
                {
                    if (safe == nullptr) return;
                    juce::String error;
                    if (! safe->editor.removeTrackSend (track, sendIdx, error)) safe->showError (error);
                    safe->requestRefresh();
                });
            }
            auto busLabel = "Track " + juce::String (b + 1) + ": " + session.tracks[(size_t) b]->name;
            if (sendIdx >= 0)
                busLabel += " (" + juce::String (cur.levelDb, 1) + " dB" + (cur.preFader ? ", pre" : "") + (cur.mute ? ", muted" : "") + ")";
            sendsMenu.addSubMenu (busLabel, busMenu);
        }
        if (! anyBus)
            sendsMenu.addItem ("No bus tracks yet", false, false, nullptr);
        menu.addSubMenu ("Aux Sends", sendsMenu);
    }

    if (! isBus || frozen)
    {
        menu.addSeparator();
        menu.addItem (frozen ? "Unfreeze track" : "Freeze track", [safe, track, frozen]
        {
            if (safe == nullptr) return;
            if (safe->session.renderRunning())
            {
                safe->showError ("A render is running: wait for it or cancel it first.");
                return;
            }
            if (safe->recorder.isRecording() || safe->closingTake)
            {
                safe->showError ("Stop the recording before freezing or unfreezing a track.");
                return;
            }
            juce::String error;
            if (frozen)
            {
                if (! safe->editor.unfreezeTrack (track, error))
                    safe->showError (error);
            }
            else
            {
                safe->closeTrackEditors();
                juce::File folder;
                juce::String trackName;
                {
                    const juce::ScopedLock sl (safe->session.lock);
                    if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size()))
                        return;
                    const auto projName = juce::File::createLegalFileName (safe->session.name.isNotEmpty() ? safe->session.name : "Untitled");
                    folder = safe->session.projectFile != juce::File()
                                 ? safe->session.projectFile.getParentDirectory().getChildFile (projName + " Frozen")
                                 : juce::File::getSpecialLocation (juce::File::userMusicDirectory).getChildFile ("Olympus Frozen");
                    trackName = safe->session.tracks[(size_t) track]->name;
                }
                const auto trackLegal = juce::File::createLegalFileName (trackName.isNotEmpty() ? trackName : ("Track " + juce::String (track + 1)));
                const auto targetWav = folder.getNonexistentChildFile (juce::String (track + 1).paddedLeft ('0', 2) + "-" + trackLegal + "-frozen", ".wav", false);
                if (! safe->editor.freezeTrack (track, targetWav, error))
                    safe->showError (error);
            }
            safe->requestRefresh();
        });
    }
    if (isMidi)
    {
        menu.addSeparator();
        menu.addItem ("Export track as MIDI...", [safe, track]
        {
            if (safe != nullptr && ! safe->refuseWhileBusy()) safe->chooseAndExportMidi (track, -1);
        });
    }
    menu.showMenuAsync (juce::PopupMenu::Options());
}

void MainComponent::showInstrumentMenu (int track)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    juce::Rectangle<int> anchor;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()))
            return;
        const auto& trk = *session.tracks[(size_t) track];
        if (trk.isBus() || ! trk.isMidi)
            return;
        const bool frozen = trk.frozen;
        if (auto* btn = arrange.instrumentButton (track))
            anchor = getLocalArea (btn, btn->getLocalBounds());
        if (anchor.isEmpty())
            anchor = juce::Rectangle<int> (arrange.getX() + 60, arrange.getY() + 80, 1, 1);

        auto pickInstrument = [safe, track, anchor]
        {
            if (safe == nullptr) return;
            if (safe->session.renderRunning())
            {
                safe->showError ("A render is running: wait for it or cancel it first.");
                return;
            }
            if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size())) return;
            if (safe->session.tracks[(size_t) track]->frozen)
            {
                safe->showError ("Unfreeze track to edit plugins.");
                return;
            }
            safe->openPluginPicker (anchor, PluginPicker::FilterMode::Instruments, [safe, track] (const juce::String& n)
            {
                if (safe == nullptr) return;
                if (safe->session.renderRunning())
                {
                    safe->showError ("A render is running: wait for it or cancel it first.");
                    return;
                }
                if (! juce::isPositiveAndBelow (track, (int) safe->session.tracks.size())) return;
                juce::String error;
                int lanes = 0;
                if (! safe->editor.setTrackInstrument (track, n, error, &lanes)) safe->showError (error);
                safe->tellLanesRemoved (lanes);
                safe->requestRefresh();
            });
        };

        if (trk.instrument != nullptr)
        {
            const bool missing = trk.instrument->instance == nullptr;
            const bool bypassed = trk.instrument->bypass;
            menu.addItem ("Open " + trk.instrument->plugin, ! missing && ! frozen, false,
                          [safe, track] { if (safe != nullptr) safe->openInstrumentEditor (track); });
            menu.addItem ("Controllers (Generic UI)...", ! missing && ! frozen, false,
                          [safe, track] { if (safe != nullptr) safe->openInstrumentEditor (track, true); });
            menu.addItem (bypassed ? "Switch on" : "Bypass", ! frozen, false, [safe, track, bypassed]
            {
                if (safe == nullptr) return;
                if (safe->session.renderRunning()) { safe->showError ("A render is running: wait for it or cancel it first."); return; }
                juce::String error;
                if (! safe->editor.bypassTrackInstrument (track, ! bypassed, error)) safe->showError (error);
                safe->requestRefresh();
            });
            menu.addSeparator();
            menu.addItem ("Change instrument...", ! frozen, false, pickInstrument);
            menu.addItem ("Remove instrument (use BasicSynth)", ! frozen, false, [safe, track]
            {
                if (safe == nullptr) return;
                if (safe->session.renderRunning()) { safe->showError ("A render is running: wait for it or cancel it first."); return; }
                safe->closeTrackEditors();
                juce::String error;
                int lanes = 0;
                if (! safe->editor.removeTrackInstrument (track, error, &lanes)) safe->showError (error);
                safe->tellLanesRemoved (lanes);
                safe->requestRefresh();
            });
            if (frozen)
            {
                menu.addSeparator();
                menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);
            }
        }
        else
        {
            menu.addItem ("Built-in: BasicSynth", false, true, nullptr);
            menu.addSeparator();
            menu.addItem ("Choose instrument...", ! frozen, false, pickInstrument);
            if (frozen)
            {
                menu.addSeparator();
                menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);
            }
        }
    }
    auto* target = arrange.instrumentButton (track);
    menu.showMenuAsync (target != nullptr ? juce::PopupMenu::Options().withTargetComponent (target)
                                          : juce::PopupMenu::Options().withTargetComponent (&arrange));
}

void MainComponent::showAddMasterPluginMenu()
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    if (session.catalog.names().isEmpty())
    {
        juce::PopupMenu menu;
        menu.addItem ("No plugin found: use PLUGINS", false, false, nullptr);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&masterFxButton));
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    openPluginPicker (masterFxButton.getBounds(), [safe] (const juce::String& n)
    {
        if (safe == nullptr) return;
        if (safe->session.renderRunning())
        {
            safe->showError ("A render is running: wait for it or cancel it first.");
            return;
        }
        juce::String error;
        if (! safe->editor.addMasterPlugin (n, -1, error))
            safe->showError (error);
        safe->requestRefresh();
    });
}

// The FX menu of the master bus: one submenu per plugin (open, bypass, wet/dry, move, remove), and Add plugin.
void MainComponent::showMasterMenu()
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        const auto& chain = session.masterChain;
        const int count = (int) chain.size();
        if (count == 0)
            menu.addItem ("No plugins on the master bus yet", false, false, nullptr);
        for (int s = 0; s < count; ++s)
        {
            const bool missing = chain[(size_t) s]->instance == nullptr;
            const bool bypassed = chain[(size_t) s]->bypass;
            const float wet = chain[(size_t) s]->wet;
            juce::PopupMenu sub;
            sub.addItem ("Open", ! missing, false, [safe, s] { if (safe != nullptr) safe->openEditor (-2, s); });
            sub.addItem ("Controllers (Generic UI)...", ! missing, false, [safe, s] { if (safe != nullptr) safe->openEditor (-2, s, true); });
            sub.addItem (bypassed ? "Switch on" : "Bypass", [safe, s, bypassed]
            {
                if (safe == nullptr) return;
                juce::String error;
                if (! safe->editor.bypassMasterPlugin (s, ! bypassed, error)) safe->showError (error);
                safe->requestRefresh();
            });
            addWetDryMenu (sub, -2, s, wet);
            sub.addItem ("Move earlier", s > 0, false, [safe, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.moveMasterPlugin (s, s - 1, e);
                safe->requestRefresh();
            });
            sub.addItem ("Move later", s < count - 1, false, [safe, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String e;
                safe->editor.moveMasterPlugin (s, s + 1, e);
                safe->requestRefresh();
            });
            sub.addSeparator();
            sub.addItem ("Remove", [safe, s]
            {
                if (safe == nullptr) return;
                safe->closeTrackEditors();
                juce::String error;
                if (! safe->editor.removeMasterPlugin (s, error)) safe->showError (error);
                safe->requestRefresh();
            });
            menu.addSubMenu (chain[(size_t) s]->plugin + (missing ? "  (not installed)" : bypassed ? "  (bypassed)" : "") + slotWetSuffix (wet), sub);
        }
    }
    menu.addSeparator();
    menu.addItem ("Add plugin...", [safe] { if (safe != nullptr) safe->showAddMasterPluginMenu(); });
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&masterFxButton));
}

void MainComponent::toggleMixer()
{
    const bool show = ! mixer.isVisible();
    if (show && pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
    }
    mixer.setVisible (show);
    mixerButton.setToggleState (show, juce::dontSendNotification);
    if (show)
        mixer.refresh();
    resized();
    repaint();
}

void MainComponent::showMixerSlotMenu (int track, int slot, juce::Rectangle<int> anchor)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    juce::PopupMenu menu;
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return;
        const std::vector<std::unique_ptr<Slot>>* chain = nullptr;
        if (track == -2)
            chain = &session.masterChain;
        else if (juce::isPositiveAndBelow (track, (int) session.tracks.size()))
            chain = &session.tracks[(size_t) track]->chain;
        if (chain == nullptr || ! juce::isPositiveAndBelow (slot, (int) chain->size()))
            return;

        const auto& s = (*chain)[(size_t) slot];
        const bool missing = s->instance == nullptr;
        const bool bypassed = s->bypass;
        const float wet = s->wet;
        const int count = (int) chain->size();
        const bool frozen = track >= 0 && session.tracks[(size_t) track]->frozen;

        menu.addItem ("Open", ! missing && ! frozen, false, [safe, track, slot] { if (safe != nullptr) safe->openEditor (track, slot); });
        menu.addItem ("Controllers (Generic UI)...", ! missing && ! frozen, false, [safe, track, slot] { if (safe != nullptr) safe->openEditor (track, slot, true); });
        menu.addItem (bypassed ? "Switch on" : "Bypass", ! frozen, false, [safe, track, slot, bypassed]
        {
            if (safe == nullptr) return;
            juce::String error;
            const bool ok = track == -2 ? safe->editor.bypassMasterPlugin (slot, ! bypassed, error)
                                        : safe->editor.bypassPlugin (track, slot, ! bypassed, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        if (! frozen)
        {
            addWetDryMenu (menu, track, slot, wet);
            addPointItem (menu, track, slot, s->postFader);
        }
        if (! frozen && track >= 0 && ! missing && s->instance->getTotalNumInputChannels() > 2)
            addSidechainMenu (menu, track, slot, s->sidechainTrack);
        menu.addItem ("Move earlier", ! frozen && slot > 0, false, [safe, track, slot]
        {
            if (safe == nullptr) return;
            safe->closeTrackEditors();
            juce::String error;
            const bool ok = track == -2 ? safe->editor.moveMasterPlugin (slot, slot - 1, error)
                                        : safe->editor.movePlugin (track, slot, slot - 1, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        menu.addItem ("Move later", ! frozen && slot < count - 1, false, [safe, track, slot]
        {
            if (safe == nullptr) return;
            safe->closeTrackEditors();
            juce::String error;
            const bool ok = track == -2 ? safe->editor.moveMasterPlugin (slot, slot + 1, error)
                                        : safe->editor.movePlugin (track, slot, slot + 1, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        menu.addSeparator();
        menu.addItem ("Remove", ! frozen, false, [safe, track, slot]
        {
            if (safe == nullptr) return;
            safe->closeTrackEditors();
            juce::String error;
            const bool ok = track == -2 ? safe->editor.removeMasterPlugin (slot, error)
                                        : safe->editor.removePlugin (track, slot, error);
            if (! ok) safe->showError (error);
            safe->requestRefresh();
        });
        if (frozen)
        {
            menu.addSeparator();
            menu.addItem ("Unfreeze track to edit plugins", false, false, nullptr);
        }
    }
    menu.showMenuAsync (juce::PopupMenu::Options().withTargetScreenArea (mixer.localAreaToGlobal (anchor)));
}

// A plugin's slot: a track's chain (track >= 0, or slot == -1 for the track's instrument), the monitor chain (track == -1), or the master chain (track == -2).
Slot* MainComponent::slotOf (int track, int slot, juce::String& error)
{
    if (track >= 0) return slot == -1 ? session.instrumentSlot (track, error) : session.slotAt (track, slot, error);
    if (track == -1) return session.monitorSlotAt (slot, error);
    if (track == -2) return session.masterSlot (slot, error);
    error = "No track " + juce::String (track);
    return nullptr;
}

void MainComponent::openSlotEditor (Slot* s, const juce::String& title, bool isTrackEditor, bool forceGeneric)
{
    const bool useGeneric = forceGeneric || ! s->instance->hasEditor();
    const std::pair<const Slot*, bool> key { s, useGeneric };
    if (auto it = windows.find (key); it != windows.end()) { it->second->toFront (true); return; }
    juce::AudioProcessorEditor* pluginEditor = useGeneric ? static_cast<juce::AudioProcessorEditor*> (new juce::GenericAudioProcessorEditor (*s->instance))
                                                          : s->instance->createEditorAndMakeActive();
    if (pluginEditor == nullptr)
    {
        showError (s->plugin + " has no editor window");   // a plugin that says it has one but gives none: said, not silent
        return;
    }
    // the window that opens now is the first of the project's (a track or the master chain), so the state the timer compares against has to
    // be the state as it is now: the periodic read only runs every 15 ticks, and an edit made and its window closed inside half a second
    // would never be noticed
    const bool firstTrackEditor = isTrackEditor && ! hasOpenTrackEditor();
    const auto winTitle = forceGeneric ? (title + " (Controllers)") : title;
    windows[key] = makeEditorWindow (winTitle, pluginEditor,
                                     [key, safe = juce::Component::SafePointer<MainComponent> (this)]
                                     {
                                         juce::MessageManager::callAsync ([safe, key]
                                         {
                                             if (safe == nullptr) return;
                                             safe->windows.erase (key);
                                             safe->monitorEditorClosed (key.first);   // its state may have changed in the window: saved if it is a monitor plugin
                                         });
                                     });
    if (firstTrackEditor)
    {
        const juce::ScopedTryLock sl (session.lock);
        if (sl.isLocked() && ! session.renderRunning())
            lastEditorHash = trackPluginStateHash();   // the same read as the timer's: a busy lock leaves it to the next look
    }
}

void MainComponent::openEditor (int track, int slot, bool forceGeneric)
{
    if (track >= 0 && slot == -1)
    {
        openInstrumentEditor (track, forceGeneric);
        return;
    }
    if (track >= 0 && juce::isPositiveAndBelow (track, (int) session.tracks.size()) && session.tracks[(size_t) track]->frozen)
    {
        showError ("Unfreeze track to edit plugins.");
        return;
    }
    juce::String error;
    auto* s = slotOf (track, slot, error);
    if (s == nullptr || s->instance == nullptr)
    {
        showError (s == nullptr ? error : "That plugin is not installed here, so there is nothing to open.");
        return;
    }
    const auto owner = track == -1 ? juce::String ("Monitor")
                     : track == -2 ? juce::String ("Master")
                                   : session.tracks[(size_t) track]->name;
    openSlotEditor (s, owner + " - " + s->plugin, track != -1, forceGeneric);
}

void MainComponent::openInstrumentEditor (int track, bool forceGeneric)
{
    if (session.renderRunning())
    {
        showError ("A render is running: wait for it or cancel it first.");
        return;
    }
    if (! juce::isPositiveAndBelow (track, (int) session.tracks.size()))
    {
        showError ("No track " + juce::String (track));
        return;
    }
    if (session.tracks[(size_t) track]->frozen)
    {
        showError ("Unfreeze track to edit plugins.");
        return;
    }
    juce::String error;
    auto* s = session.instrumentSlot (track, error);
    if (s == nullptr || s->instance == nullptr)
    {
        showError (s == nullptr ? error : "That plugin is not installed here, so there is nothing to open.");
        return;
    }
    openSlotEditor (s, "Track " + juce::String (track + 1) + juce::String::fromUTF8 (" \xe2\x80\x94 ") + s->plugin, true, forceGeneric);
}

void MainComponent::closeEditors() { windows.clear(); }

// The editors of the project's plugins (tracks and master): a monitor plugin's window stays open across NEW and OPEN, and when a track is removed or rendered.
void MainComponent::closeTrackEditors()
{
    for (auto it = windows.begin(); it != windows.end();)
    {
        bool monitorSlot = false;
        for (auto& m : session.monitor)
            monitorSlot = monitorSlot || m.get() == it->first.first;
        it = monitorSlot ? std::next (it) : windows.erase (it);
    }
}

// ---- the monitor chain ---------------------------------------------------------------------------------------------------------------
// Read once, after the catalog has its plugins. A file that is not a monitor chain (or is newer) is kept as it is: nothing is saved over it.
// Safe start: the pedal is written around the read, so a crash in a plugin's load leaves it for the next start, which then skips the chain
// (monitorSkipped, set in the constructor). A skipped chain is unread: nothing is saved over monitor.xml until PLUGINS loads it.
void MainComponent::loadMonitorChain()
{
    if (monitorLoaded || monitorSkipped)
        return;
    const auto pedal = Settings::monitorPedalFile (opts.settingsFile);
    pedal.getParentDirectory().createDirectory();
    pedal.replaceWithText ("loading the monitor chain\n");
    juce::StringArray problems;
    monitorLoaded = session.loadMonitor (Settings::monitorFile (opts.settingsFile), problems);
    monitorProblem = monitorLoaded ? juce::String() : problems.joinIntoString (" ");
    refreshMonitorStrip();
    adoptDeviceRate(); // the chain's plugins were made at the session's rate, which may not be the device's yet: they are prepared again here, so the pedal stays until it is done
    pedal.deleteFile();
}

// PLUGINS > Load saved monitor chain: the chain the last start skipped, read now (the pedal around it, as at start).
void MainComponent::loadSkippedMonitorChain()
{
    monitorSkipped = false;
    loadMonitorChain();
    updateTransport();
    repaint();
}

// The last project, at start (the window's own startup, unless the command line named one). Skipped when the last start died opening it.
void MainComponent::openLastProjectAtStart()
{
    const juce::File last (settings.lastProject);
    if (! last.existsAsFile() || projectSkipped)
        return;
    const auto pedal = Settings::projectPedalFile (opts.settingsFile);
    pedal.getParentDirectory().createDirectory();
    pedal.replaceWithText ("opening the last project\n");
    openProject (last);
    pedal.deleteFile();
}

// Writes the chain beside settings.xml. Never before the chain was read: an unread file is not overwritten.
void MainComponent::saveMonitorChain()
{
    if (! monitorLoaded)
        return;
    juce::String error;
    if (! session.saveMonitor (Settings::monitorFile (opts.settingsFile), error))
        showError (error);
}

void MainComponent::monitorEditorClosed (const Slot* slot)
{
    for (auto& m : session.monitor)
        if (m.get() == slot)
        {
            saveMonitorChain();
            return;
        }
}

double MainComponent::monitorLatencyMs() const
{
    const double rate = device.running && device.rate > 0.0 ? device.rate : (session.sampleRate > 0.0 ? session.sampleRate : 48000.0);
    // Paint and the timer read this: they never wait for Session::lock (a render holds it for its whole run). Only re-read under a try-lock
    // when session.revision changed; keep the last value while the lock is busy or a render runs.
    const auto rev = session.revision.load (std::memory_order_acquire);
    if (rev != monitorLatencyCacheRevision)
    {
        const juce::ScopedTryLock sl (session.lock);
        if (sl.isLocked() && ! session.renderRunning())
        {
            int sum = 0;
            if (! session.monitorBypass)
                for (auto& s : session.monitor) sum += s->latency();
            monitorLatencyCacheSamples = sum;
            monitorLatencyCacheRevision = rev;
        }
    }
    return 1000.0 * (double) monitorLatencyCacheSamples / rate;
}

bool MainComponent::addMonitorPlugin (const juce::String& name)
{
    if (! monitorLoaded)
    {
        showError (monitorProblem.isNotEmpty() ? "The monitor chain could not be read, so it is not changed: " + monitorProblem
                                               : juce::String ("The monitor chain is read after the plugin scan has finished."));
        return false;
    }
    juce::String error;
    if (! session.addMonitorPlugin (name, -1, error)) { showError (error); return false; }
    saveMonitorChain();
    refreshMonitorStrip();
    return true;
}

void MainComponent::removeMonitorPlugin (int index)
{
    if (! monitorLoaded) return;
    juce::String error;
    auto* slot = session.monitorSlotAt (index, error);
    if (slot == nullptr) { showError (error); return; }
    windows.erase ({ slot, false });
    windows.erase ({ slot, true });   // its editors close with it
    if (! session.removeMonitorPlugin (index, error)) { showError (error); return; }
    saveMonitorChain();
    refreshMonitorStrip();
}

void MainComponent::moveMonitorPlugin (int index, int to)
{
    if (! monitorLoaded) return;
    juce::String error;
    if (! session.moveMonitorPlugin (index, to, error)) { showError (error); return; }
    saveMonitorChain();
    refreshMonitorStrip();
}

void MainComponent::setMonitorPluginBypass (int index, bool bypass)
{
    if (! monitorLoaded) return;
    juce::String error;
    if (! session.setMonitorPluginBypass (index, bypass, error)) { showError (error); return; }
    saveMonitorChain();
    refreshMonitorStrip();
}

void MainComponent::setMonitorBypassed (bool bypass)
{
    if (! monitorLoaded) return;
    session.setMonitorBypass (bypass);
    saveMonitorChain();
    refreshMonitorStrip();
}

// The strip's buttons follow the chain: one per plugin. The buttons are rebuilt only when their number changes (a button is never deleted
// by its own click); the names, the lamps and the CORRECTION switch are set each time.
void MainComponent::refreshMonitorStrip()
{
    bool changed = false;
    const int count = (int) session.monitor.size();
    if (monitorButtons.size() != count)
    {
        monitorButtons.clear();
        for (int i = 0; i < count; ++i)
        {
            auto* b = monitorButtons.add (new MonitorSlotButton());
            b->setClickingTogglesState (false);
            b->setWantsKeyboardFocus (false);
            addAndMakeVisible (b);
            b->onClick = [this, b] { if (const int at = monitorButtons.indexOf (b); at >= 0) openEditor (-1, at); };
            b->onShiftClick = [this, b] { if (const int at = monitorButtons.indexOf (b); at >= 0) setMonitorPluginBypass (at, ! session.monitor[(size_t) at]->bypass); };
            b->onMenu = [this, b] { if (const int at = monitorButtons.indexOf (b); at >= 0) showMonitorMenu (at); };
        }
        resized();
        changed = true;
    }
    for (int i = 0; i < count; ++i)
    {
        auto* b = monitorButtons[i];
        const auto& slot = *session.monitor[(size_t) i];
        if (b->getButtonText() != slot.plugin) { b->setButtonText (slot.plugin); changed = true; }
        const bool isMissing = slot.instance == nullptr;
        if (b->missing != isMissing) { b->missing = isMissing; b->repaint(); changed = true; }
        // lit when it is installed and on; a bypassed or missing plugin is dark (a missing one reads in red)
        const bool lit = slot.instance != nullptr && ! slot.bypass;
        if (b->getToggleState() != lit) { b->setToggleState (lit, juce::dontSendNotification); changed = true; }
        const auto tip = isMissing ? juce::String ("Not installed on this computer: its name is in red. It passes the audio through and keeps its settings.")
                                   : juce::String ("Click: open its window. Shift-click: bypass. Right-click: the menu.");
        if (b->getTooltip() != tip) b->setTooltip (tip);
    }
    const auto correction = juce::String (session.monitorBypass ? "Bypass" : "Correction on");
    if (monitorBypassButton.getButtonText() != correction) { monitorBypassButton.setButtonText (correction); changed = true; }
    if (monitorBypassButton.getToggleState() != ! session.monitorBypass) { monitorBypassButton.setToggleState (! session.monitorBypass, juce::dontSendNotification); changed = true; }
    const double latMs = monitorLatencyMs();
    if (std::abs (latMs - lastMonitorLatencyMs) > 1e-6)
    {
        lastMonitorLatencyMs = latMs;
        changed = true;
    }
    if (changed)
    {
        repaint (monitorStrip);
        repaint (noteStrip);
    }
}

// The menu of a monitor plugin: its window, its bypass, wet/dry, its place, and its removal (the chain is saved after each).
void MainComponent::showMonitorMenu (int index)
{
    juce::String error;
    auto* slot = session.monitorSlotAt (index, error);
    if (slot == nullptr) return;
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    const bool missing = slot->instance == nullptr, bypassed = slot->bypass;
    const int count = (int) session.monitor.size();
    juce::PopupMenu menu;
    menu.addSectionHeader (slot->plugin + (missing ? "  (not installed)" : bypassed ? "  (bypassed)" : "") + slotWetSuffix (slot->wet));
    menu.addItem ("Open", ! missing, false, [safe, slot]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->openEditor (-1, i); return; }
    });
    menu.addItem ("Controllers (Generic UI)...", ! missing, false, [safe, slot]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->openEditor (-1, i, true); return; }
    });
    menu.addItem (bypassed ? "Switch on" : "Bypass", [safe, slot, bypassed]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->setMonitorPluginBypass (i, ! bypassed); return; }
    });
    addWetDryMenu (menu, -1, index, slot->wet);
    menu.addSeparator();
    menu.addItem ("Move left", index > 0, false, [safe, index] { if (safe != nullptr) safe->moveMonitorPlugin (index, index - 1); });
    menu.addItem ("Move right", index < count - 1, false, [safe, index] { if (safe != nullptr) safe->moveMonitorPlugin (index, index + 1); });
    menu.addSeparator();
    menu.addItem ("Remove", [safe, slot]
    {
        if (safe == nullptr) return;
        for (int i = 0; i < (int) safe->session.monitor.size(); ++i)
            if (safe->session.monitor[(size_t) i].get() == slot) { safe->removeMonitorPlugin (i); return; }
    });
    menu.showMenuAsync (juce::PopupMenu::Options());
}

// The plugins to add to the monitor chain: opens the searchable PluginPicker anchored at the '+' button.
void MainComponent::showAddMonitorMenu()
{
    if (! monitorLoaded)
    {
        showError (monitorProblem.isNotEmpty() ? "The monitor chain could not be read, so it is not changed: " + monitorProblem
                                               : juce::String ("The monitor chain is read after the plugin scan has finished."));
        return;
    }
    if (session.catalog.names().isEmpty())
    {
        juce::PopupMenu menu;
        menu.addItem ("No plugin found: use PLUGINS", false, false, nullptr);
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&monitorAddButton));
        return;
    }
    const auto safe = juce::Component::SafePointer<MainComponent> (this);
    openPluginPicker (monitorAddButton.getBounds(), [safe] (const juce::String& n)
    {
        if (safe != nullptr) safe->addMonitorPlugin (n);
    });
}

// ---- autosave and recovery ----------------------------------------------------------------------------------------------------------
juce::File MainComponent::autosaveFileFor (const juce::File& project) const
{
    return project.getSiblingFile (project.getFileName() + ".autosave");   // "mix.olympus.autosave": never a project (saveTo adds .olympus, the chooser filters *.olympus)
}

juce::File MainComponent::untitledAutosaveFile() const
{
    return opts.settingsFile.getSiblingFile ("autosave-untitled.olympus");
}

juce::File MainComponent::autosaveFile() const
{
    return session.projectFile != juce::File() ? autosaveFileFor (session.projectFile) : untitledAutosaveFile();
}

// Writes the project to its autosave file (Session::saveCopy: the session keeps its name, file and dirty flag). Nothing when there are no
// changes, or while a render holds the session.
bool MainComponent::autosaveNow()
{
    if (! session.dirty || session.renderRunning())
        return false;
    juce::String error;
    if (! session.saveCopy (autosaveFile(), error))
    {
        // one message per failure streak, not one every interval
        if (! autosaveFailing) showError ("Autosave failed: " + error);
        autosaveFailing = true;
        return false;
    }
    autosaveFailing = false;
    declinedAutosave = juce::File();   // the file is this session's work now
    return true;
}

// Deletes the autosave of the session as it is now (its project's, or the untitled one). Another project's autosave is never touched.
void MainComponent::deleteAutosaves()
{
    deleteUnlessDeclined (autosaveFile());
}

// Deletes the autosave of work that was discarded, but not one that OPEN offered and the user declined: that was never this session's.
void MainComponent::deleteUnlessDeclined (const juce::File& autosave)
{
    if (autosave != declinedAutosave)
        autosave.deleteFile();
}

bool MainComponent::offerRecovery (bool opened)
{
    // a named project's autosave counts when it is newer than the project; an untitled one counts when it exists
    juce::File autosave, project;
    if (session.projectFile != juce::File())
    {
        const auto named = autosaveFileFor (session.projectFile);
        if (named.existsAsFile() && named.getLastModificationTime() > session.projectFile.getLastModificationTime())
        {
            autosave = named;
            project = session.projectFile;
        }
    }
    // (after an OPEN only the project's own one is about what was opened)
    if (autosave == juce::File() && ! opened && untitledAutosaveFile().existsAsFile())
        autosave = untitledAutosaveFile();
    if (autosave == juce::File())
        return false;
    bool open = false;
    {
        const DialogBusy busy (dialogOpen);
        open = askRecover && askRecover (opened ? "Olympus found unsaved work on " + project.getFileName() + " that is newer than the project. Open it?"
                                                : juce::String ("Olympus found unsaved work from the last session. Open it?"));
    }
    if (open)
    {
        if (! recoverFrom (autosave, project))
            declinedAutosave = autosave;   // it could not be read, but it is still the user's only copy of that work
    }
    else if (opened)
        declinedAutosave = autosave;   // kept, and offered again at the next open
    else
        autosave.deleteFile();   // Ignore: the work is dropped
    return true;
}

// Loads an autosave as the session, with changes, and the project file it belongs to (none for an untitled one), so the next Save writes
// the real file. The settings keep the project as the last one opened.
bool MainComponent::recoverFrom (const juce::File& autosave, const juce::File& project)
{
    stopRecording();
    closeTrackEditors();
    source.halt();
    const auto pedal = Settings::projectPedalFile (opts.settingsFile);
    pedal.getParentDirectory().createDirectory();
    pedal.replaceWithText ("recovering the last project\n");
    struct PedalGuard { juce::File f; ~PedalGuard() { f.deleteFile(); } } pedalGuard { pedal };
    juce::String error;
    if (! session.load (autosave, error))
    {
        showError (error);
        return false;
    }
    lastEditorHash = 0;
    loadedProjectMtime = project != juce::File() ? project.getLastModificationTime() : juce::Time();
    session.projectFile = project;
    session.dirty = true;
    editor.clearUndo();
    clearMasterClip();
    adoptDeviceRate();
    arrange.selected = {};
    arrange.selectedMidi = {};
    if (pianoRoll.isVisible())
    {
        pianoRoll.clearTarget();
        pianoRoll.setVisible (false);
        resized();
    }
    seek (0);
    refreshNow();
    arrange.zoomToFit();
    arrange.repaint();
    if (session.warnings.size() > 0)
        showError ("Recovered with notes:\n\n" + session.warnings.joinIntoString ("\n"));
    return true;
}

bool MainComponent::hasOpenTrackEditor() const
{
    for (const auto& [key, win] : windows)
    {
        bool isMonitor = false;
        for (const auto& m : session.monitor)
            if (m.get() == key.first) { isMonitor = true; break; }
        if (! isMonitor)
            return true;
    }
    return false;
}

juce::int64 MainComponent::trackPluginStateHash() const
{
    juce::uint64 h = 14695981039346656037ULL;
    auto hashSlot = [&h, this] (const Slot& s)
    {
        const auto mb = session.stateOf (s);
        const auto* data = static_cast<const juce::uint8*> (mb.getData());
        const size_t n = mb.getSize();
        h ^= (juce::uint64) n;
        h *= 1099511628211ULL;
        for (size_t i = 0; i < n; ++i)
        {
            h ^= data[i];
            h *= 1099511628211ULL;
        }
    };
    for (const auto& t : session.tracks)
    {
        if (t->instrument != nullptr)
            hashSlot (*t->instrument);
        for (const auto& s : t->chain)
            hashSlot (*s);
    }
    for (const auto& s : session.masterChain)
        hashSlot (*s);
    return h == 0 ? 1 : (juce::int64) h;
}

bool MainComponent::checkExternalProjectChange()
{
    if (session.projectFile == juce::File() || session.renderRunning() || dialogOpen || closingTake || recorder.isRecording() || isPlaying()
        || masterGesture != nullptr || masterFader.isMouseButtonDown() || arrange.isInteracting() || mixer.isInteracting())
        return false;
    if (! session.projectFile.existsAsFile())
        return false;
    const auto mtime = session.projectFile.getLastModificationTime();
    if (loadedProjectMtime == juce::Time())
    {
        loadedProjectMtime = mtime;
        return false;
    }
    if (mtime == loadedProjectMtime)
        return false;
    if (hasOpenTrackEditor())
    {
        const juce::ScopedTryLock sl (session.lock);
        if (! sl.isLocked())
            return false;
        const auto hash = trackPluginStateHash();
        if (lastEditorHash != 0 && hash != lastEditorHash)
            session.dirty = true;
        lastEditorHash = hash;
    }
    if (session.dirty)
    {
        bool reload = false;
        {
            const DialogBusy busy (dialogOpen);
            reload = askReload && askReload ("The project file was changed on disk (for example by the MCP server). Reload it and lose the unsaved changes in this window?");
        }
        if (! reload)
        {
            loadedProjectMtime = mtime;
            return false;
        }
    }
    const auto file = session.projectFile;
    const auto discarded = autosaveFile();
    if (! openProject (file))
    {
        loadedProjectMtime = mtime; // a file that cannot be opened is not retried on every tick (each try halts the transport)
        return false;
    }
    loadedProjectMtime = mtime;
    deleteUnlessDeclined (discarded);
    return true;
}

// ---- timer, keys, layout -----------------------------------------------------------------------------------------------------
void MainComponent::timerCallback()
{
    diag.heartbeatMs.store (juce::Time::getMillisecondCounterHiRes());
    if (loadingProject || closingTake)
        return;   // the open's or the take's pump runs this timer too; nothing of the session is read while it is built or closed
    if (++diagTick >= 30)
    {
        diagTick = 0;
        diag.flush ("lockMissed=" + juce::String (session.missedBlocks.load()) + " playing=" + juce::String (isPlaying() ? 1 : 0) + " pos="
                    + juce::String ((double) position() / juce::jmax (1.0, session.sampleRate), 2) + "s " + deviceSummary());
    }
    // A render holds the session's lock for its whole run and writes the plugins: while it runs the timer never waits for the lock (the
    // arrangement tries it) and reads no plugin. The latency flag stays set until the render is over.
    const bool rendering = session.renderRunning();
    // a device start that found a render holding the session's lock: tried again here, where waiting for that lock is allowed again
    if (! rendering && pendingDeviceStart.has_value())
    {
        // a copy: applying it may stop a take, whose pump can put a newer start in pendingDeviceStart
        const auto pending = *pendingDeviceStart;
        applyDeviceStart (pending);
    }
    // The audio copy of the transport is not taken here: every change that moves it calls syncTransport (refreshNow, the loop, the arrangement's
    // edits). A timer that took the session's lock would make the audio callback's try-lock miss a block now and then.
    syncPlayhead();
    arrange.showInputLevels = ! isPlaying() || recorder.isRecording();
    updateRecording();
    automation.tick (position(), isPlaying()); // the automation writer: a no-op while a render runs
    if (mixer.isVisible())
        mixer.tickMeters();
    updateMaster (juce::Time::getMillisecondCounterHiRes());   // the master's meter, peak read-out and CLIP: the only reader of the master's peaks
    updateEngineReport (juce::Time::getMillisecondCounterHiRes());   // the engine report for the server (engine.json), while it plays or records
    // a plugin reported a new latency (its listener only sets a flag): the tracks' delays follow it, and the read-outs below show it
    if (! rendering && session.takeLatencyChange())
    {
        session.updateLatencies();
        syncTransport(); // the end of the audio includes the longest chain's latency: the callback's copy follows it
        repaint (noteStrip);
    }
    arrange.refresh();
    if (rendering)
        return;
    if (pianoRoll.isVisible())
        pianoRoll.refresh();
    if (mixer.isVisible())
        mixer.refresh();
    updateTransport();
    // the autosave: every kAutosaveInterval seconds, the project is written beside its file if it has changes (autosaveNow); deferred
    // during playback or recording so disk IO and Session::lock never contend with the audio callback.
    if (! isPlaying() && ! recorder.isRecording()
        && juce::Time::getMillisecondCounterHiRes() - lastAutosaveMs >= kAutosaveInterval * 1000.0)
    {
        lastAutosaveMs = juce::Time::getMillisecondCounterHiRes();
        autosaveNow();
    }
    // A plugin edited in its own window changes the project: notice it by what the plugins would save. Read every 15 ticks while a track
    // plugin window is open, and once more when the last one closes (so an edit made just before the close is not lost). Skipped while
    // playing or recording so getStateInformation and Session::lock do not disturb real-time audio.
    if (! isPlaying() && ! recorder.isRecording())
    {
        const bool closing = ! hasOpenTrackEditor();
        if (! (closing ? lastEditorHash == 0 : (++tick % 15 != 0)))
        {
            const juce::ScopedTryLock sl (session.lock);
            if (sl.isLocked())
            {
                const auto hash = trackPluginStateHash();
                if (lastEditorHash != 0 && hash != lastEditorHash) session.dirty = true;
                lastEditorHash = closing ? 0 : hash;
            }
        }
    }
    if (++externalCheckTick >= 15)
    {
        externalCheckTick = 0;
        checkExternalProjectChange();
    }
}

// The keys. The window owns the transport and the clip keys; the arrangement takes only its selection and nudges (arrows, Escape).
// Keys typed into a text editor never get here (or are ignored by the window).
bool MainComponent::keyPressed (const juce::KeyPress& key)
{
    if (loadingProject || closingTake)
        return true;
    const auto code = key.getKeyCode();
    const auto text = lowerCase (key.getTextCharacter());
    const auto mods = key.getModifiers();
    const bool cmd = mods.isCommandDown(), shift = mods.isShiftDown();
    const auto is = [text, code] (juce::juce_wchar c) { return text == c || lowerCase ((juce::juce_wchar) code) == c; };
    // a text editor (the tempo field, track rename, knob entry) keeps its own keys
    const bool typing = bpmField.hasKeyboardFocus (true)
                        || dynamic_cast<juce::TextEditor*> (juce::Component::getCurrentlyFocusedComponent()) != nullptr;

    if (cmd)
    {
        if (is ('z')) { if (shift) redoEdit(); else undoEdit(); return true; }
        if (is ('s')) { if (shift) saveProjectAs(); else saveProject(); return true; }
        if (is ('o')) { openButton.triggerClick(); return true; }
        if (is ('n')) { newButton.triggerClick(); return true; }
        if (typing) return false;
        if (is ('d')) { arrange.duplicateSelected(); return true; }
        if (is ('c')) { arrange.copySelected(); return true; }
        if (is ('x')) { arrange.cutSelected(); return true; }
        if (is ('v')) { syncPlayhead(); arrange.pasteAtPlayhead(); return true; }
        if (is ('a'))
        {
            if (! pianoRoll.isVisible() || arrange.hasKeyboardFocus (true))
            {
                arrange.selectAll();
                return true;
            }
            return false;
        }
        return false;
    }
    if (typing)
        return false;
    if (code == juce::KeyPress::spaceKey) { togglePlay(); updateTransport(); return true; }
    if (code == juce::KeyPress::returnKey) { rewind(); updateTransport(); return true; }
    if (code == juce::KeyPress::deleteKey || code == juce::KeyPress::backspaceKey) { arrange.deleteSelected(); return true; }
    if (code == juce::KeyPress::homeKey) { seek (0); syncPlayhead(); updateTransport(); return true; }
    if (code == juce::KeyPress::endKey) { seek (session.length()); syncPlayhead(); updateTransport(); return true; }
    if (is (',') || is ('.')) { jumpToMarker (is ('.')); syncPlayhead(); updateTransport(); return true; }
    if (is ('r')) { toggleRecord(); return true; }
    if (is ('s')) { syncPlayhead(); arrange.splitAtPlayhead(); return true; }
    if (is ('m')) { syncPlayhead(); arrange.addMarkerAtPlayhead(); return true; }
    if (is ('l')) { toggleLoop(); return true; }
    if (is ('i')) { setPunchEdge (false); return true; }
    if (is ('o')) { setPunchEdge (true); return true; }
    if (is ('+') || is ('=')) { zoomBy (1.5); return true; }
    if (is ('-')) { zoomBy (1.0 / 1.5); return true; }
    return false;
}

void MainComponent::resized()
{
    loadingOverlay.setBounds (getLocalBounds());
    auto r = getLocalBounds();
    const int w = r.getWidth();
    const int rowA = 12, rowB = 46, h = 26, hb = 30, hc = 28;

    // row A: the project and the tracks, the audio devices
    int x = 290;
    for (auto* b : { &newButton, &openButton, &libraryButton, &saveButton, &saveAsButton })
    {
        const int bw = b == &saveAsButton ? 60 : b == &libraryButton ? 40 : 54;
        b->setBounds (x, rowA, bw, h);
        x += bw + 4;
    }
    x += 6;
    addTrackButton.setBounds (x, rowA, 74, h);
    x += 78;
    addMidiButton.setBounds (x, rowA, 62, h);
    x += 66;
    addBusButton.setBounds (x, rowA, 58, h);
    x += 62;
    importButton.setBounds (x, rowA, 82, h);
    x += 86;
    pluginsButton.setBounds (x, rowA, 66, h);
    x += 70;
    renderButton.setBounds (x, rowA, 88, h);
    x += 92;
    exportButton.setBounds (x, rowA, 68, h);
    x += 72;
    audioButton.setBounds (x, rowA, 68, h);
    guideButton.setBounds (w - kMargin - 70, rowA, 70, h);

    // row B: the transport, then the zoom. It ends at 1258 px, inside the 1280 px design width (the nameplate ends at 266).
    x = 280;
    rewindButton.setBounds (x, rowB, 34, hb);       x += 40;
    playButton.setBounds (x, rowB, 66, hb);         x += 70;
    recordButton.setBounds (x, rowB, 60, hb);       x += 64;
    loopButton.setBounds (x, rowB, 60, hb);         x += 64;
    metronomeButton.setBounds (x, rowB, 56, hb);    x += 58;
    countInButton.setBounds (x, rowB, 72, hb);      x += 76;
    punchButton.setBounds (x, rowB, 60, hb);        x += 64;
    bpmField.setBounds (x, rowB, 60, hb);           x += 66;
    signatureBox.setBounds (x, rowB, 62, hb);       x += 66;
    snapButton.setBounds (x, rowB, 52, hb);         x += 56;
    gridBox.setBounds (x, rowB, 76, hb);            x += 82;
    undoButton.setBounds (x, rowB, 50, hb);         x += 54;
    redoButton.setBounds (x, rowB, 50, hb);         x += 54;
    zoomOutButton.setBounds (x, rowB, 28, hb);      x += 32;
    zoomInButton.setBounds (x, rowB, 28, hb);       x += 32;
    zoomFitButton.setBounds (x, rowB, 40, hb);      x += 44;
    mixerButton.setBounds (x, rowB, 56, hb);

    // row C: the device's summary, the take's time or the track count, and the position
    positionBox = { w - kMargin - 184, kRowC, 184, hc };
    // the live loudness read-out follows the master section; the device line starts after it
    liveLoudnessLabel.setBounds (380, kRowC, 232, hc);
    deviceLabel.setBounds (618, kRowC, juce::jmax (120, positionBox.getX() - 154 - 618), hc);
    // the master section, in row C left of the device line (x 16 to 372): MASTER (painted), the fader, the stereo meter's two bars, the peak
    // read-out, the LUFS button, the CLIP lamp and the FX button
    masterFader.setBounds (68, kRowC + 6, 80, 16);
    masterBarLeft = { 152.0f, (float) kRowC + 4.0f, 36.0f, 9.0f };
    masterBarRight = { 152.0f, (float) kRowC + 15.0f, 36.0f, 9.0f };
    masterPeakLabel.setBounds (192, kRowC, 46, hc);
    loudnessButton.setBounds (242, kRowC + 2, 36, hc - 4);
    masterClipLamp.setBounds (282, kRowC, 42, hc);
    masterFxButton.setBounds (326, kRowC + 2, 46, hc - 4);

    noteStrip = { kMargin, r.getHeight() - kMargin - ui::kNoteStripHeight, w - 2 * kMargin, ui::kNoteStripHeight };
    bodyArea = { kMargin, kBodyTop, w - 2 * kMargin, noteStrip.getY() - 10 - kBodyTop };
    if (pianoRoll.isVisible() || mixer.isVisible())
    {
        const int gap = 6;
        const int avail = juce::jmax (0, bodyArea.getHeight() - gap);
        const int arrangeH = juce::roundToInt (avail * bodySplitRatio);
        arrange.setBounds (bodyArea.withHeight (arrangeH));
        splitterBar.setBounds (bodyArea.getX(), arrange.getBottom(), bodyArea.getWidth(), gap);
        splitterBar.setVisible (true);
        const auto bottomBounds = juce::Rectangle<int> (bodyArea.getX(), arrange.getBottom() + gap,
                                                        bodyArea.getWidth(), juce::jmax (0, bodyArea.getBottom() - (arrange.getBottom() + gap)));
        if (pianoRoll.isVisible())
            pianoRoll.setBounds (bottomBounds);
        else
            mixer.setBounds (bottomBounds);
    }
    else
    {
        splitterBar.setVisible (false);
        arrange.setBounds (bodyArea);
    }

    // the MONITOR strip: the label on the left, the chain's plugins, '+', the chain's latency and the CORRECTION switch on the right
    monitorStrip = { kMargin, kMonitorTop, w - 2 * kMargin, kMonitorHeight };
    monitorBypassButton.setBounds (monitorStrip.getRight() - 176, monitorStrip.getY(), 176, kMonitorHeight);
    monitorAddButton.setBounds (monitorPlusX (monitorStrip), monitorStrip.getY(), 28, kMonitorHeight);
    const int first = monitorStrip.getX() + 96, last = monitorPlusX (monitorStrip) - 8;
    const int n = monitorButtons.size(), gap = 6;
    const int each = n > 0 ? juce::jlimit (64, 160, (last - first - gap * (n - 1)) / n) : 0;
    for (int i = 0; i < n; ++i)
        monitorButtons[i]->setBounds (first + i * (each + gap), monitorStrip.getY(), each, kMonitorHeight);
}

void MainComponent::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    const auto clip = g.getClipBounds();
    if (clip.intersects (juce::Rectangle<int> (0, 0, getWidth(), kHeaderHeight)))
        ui::hw::drawHeaderPlate (g, juce::Rectangle<float> (0.0f, 0.0f, (float) getWidth(), (float) kHeaderHeight - 6.0f));
    if (clip.intersects (juce::Rectangle<int> (kMargin, 8, 250, 66)))
        ui::hw::drawNameplate (g, { kMargin, 8, 250, 66 }, "Olympus", "Studio", "Pantheon plugins", ! session.tracks.empty(), 24.0f);

    // the position read-out, on glass
    if (clip.intersects (positionBox))
    {
        ui::hw::drawGlass (g, positionBox.toFloat(), 3.0f, colours::highlight);
        g.setColour (colours::highlight);
        g.setFont (ui::lcdFont (14.0f));
        g.drawText (positionText (session, position()), positionBox.reduced (8, 0), juce::Justification::centredRight);
        ui::hw::drawGlassOverlay (g, positionBox.toFloat(), 3.0f, false);
    }

    // beside the position: the time of the take in progress in red, else the track count and the sample rate
    const juce::Rectangle<int> readoutArea { positionBox.getX() - 148, kRowC, 140, 28 };
    if (clip.intersects (readoutArea))
    {
        juce::String readout;
        juce::Colour colour = colours::dim;
        if (recorder.isRecording())
        {
            readout = "REC  " + timeText ((juce::int64) recorder.framesRecorded(), device.rate);
            colour = colours::bad;
        }
        else
        {
            readout = juce::String ((int) session.tracks.size()) + (session.tracks.size() == 1 ? " track" : " tracks")
                      + (session.sampleRate > 0.0 ? "  " + juce::String (session.sampleRate / 1000.0, 1) + " kHz" : juce::String());
        }
        ui::hw::drawLabel (g, readout, readoutArea, juce::Justification::centredRight, colour, 10.5f);
    }
    // the MONITOR strip: its label, a hint while the chain is empty, and the chain's latency beside the CORRECTION switch
    if (clip.intersects (monitorStrip))
    {
        ui::hw::drawLabel (g, "MONITOR", { monitorStrip.getX(), monitorStrip.getY(), 90, monitorStrip.getHeight() }, juce::Justification::centredLeft, colours::dim, 10.5f);
        if (monitorButtons.isEmpty())
            ui::hw::drawLabel (g, "no plugin: the headphones hear the mix as it is", { monitorStrip.getX() + 96, monitorStrip.getY(), 400, monitorStrip.getHeight() },
                               juce::Justification::centredLeft, colours::dim, 10.0f);
        ui::hw::drawLabel (g, "latency " + juce::String (monitorLatencyMs(), 1) + " ms", monitorLatencyArea (monitorStrip), juce::Justification::centredRight,
                           colours::dim, 10.0f);
    }
    // the master section: its label, and the stereo meter's bars (the track meter's ballistics and colours, on the kit's slot)
    const juce::Rectangle<int> masterLabelArea { kMargin, kRowC, 50, 28 };
    if (clip.intersects (masterLabelArea))
        ui::hw::drawLabel (g, "MASTER", masterLabelArea, juce::Justification::centredLeft, colours::dim, 10.5f);
    if (clip.intersects (masterBarLeft.getUnion (masterBarRight).expanded (2.0f, 2.0f).toNearestInt()))
    {
        for (const auto* bar : { &masterBarLeft, &masterBarRight })
        {
            g.setColour (colours::panelEdge);
            g.fillRoundedRectangle (bar->expanded (0.0f, 1.0f), 2.0f);
        }
        paintLevelBar (g, masterBarLeft, masterLeft);
        paintLevelBar (g, masterBarRight, masterRight);
    }
    if (clip.intersects (noteStrip))
        ui::drawNoteStrip (g, noteStrip, notes());
}
}
