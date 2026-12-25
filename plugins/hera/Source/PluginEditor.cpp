// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The editor: its layout, and what each control is bound to.

#include "PluginEditor.h"

#include <pantheon/ui/Aspect.h>

using namespace hera;
namespace hw = ui::hw;

namespace
{
constexpr int headerHeight = 84;
constexpr int kKnobs = 10;
constexpr int cellWidth = 96;
constexpr int cellHeight = 108;
constexpr int rowHeight = 34;
constexpr int kTimerHz = 30;
constexpr int kWidth = 24 + kKnobs * cellWidth, kHeight = ui::editorHeightFor (kWidth); // 16:10, the kit's shape
constexpr int displayHeight = kHeight - (headerHeight + 10 + 8 + cellHeight + 8 + rowHeight + 10 + ui::kNoteStripHeight + 12); // the display takes what the rest leaves
}

HeraEditor::HeraEditor (HeraProcessor& p)
    : AudioProcessorEditor (&p),
      threshold (p.apvts, id::threshold, "THRESH", "The level (peak of a sine, in dB) above which the sound is turned down. The knee is around it.", ui::Knob::Layout::below),
      ratio (p.apvts, id::ratio, "RATIO", "How many dB the sound has to rise past the threshold for 1 dB more to come out. 20:1 is nearly a limiter.", ui::Knob::Layout::below),
      attack (p.apvts, id::attack, "ATTACK", "How fast the gain goes down (63% of the way in this time). Slow lets the transient through, fast takes it away.", ui::Knob::Layout::below),
      release (p.apvts, id::release, "RELEASE", "How fast the gain comes back (63% of the way in this time). Not used with AUTO release.", ui::Knob::Layout::below),
      hold (p.apvts, id::hold, "HOLD", "How long the gain stays down after the level falls below it, before RELEASE starts: it keeps a low note or a pulse from being let go of between its peaks. 0 is none. Not used with AUTO release.", ui::Knob::Layout::below),
      knee (p.apvts, id::knee, "KNEE", "How gradually it starts compressing around THRESH: 0 is hard, 24 dB is gentle.", ui::Knob::Layout::below),
      makeup (p.apvts, id::makeup, "MAKEUP", "Gain after the compressor (added to AUTO makeup when that is on).", ui::Knob::Layout::below),
      mix (p.apvts, id::mix, "MIX", "100%: the compressed sound. Less: it is blended with the dry sound (parallel compression keeps the transients and lifts the body).", ui::Knob::Layout::below),
      link (p.apvts, id::link, "LINK", "100%: both channels get the same gain (the louder one decides), so the image does not move. 0%: each channel on its own.", ui::Knob::Layout::below),
      hpf (p.apvts, id::hpf, "SC HPF", "A high-pass on what the detector listens to (not on the sound), so the bass does not make the compressor pump. Off at 20 Hz.", ui::Knob::Layout::below),
      detector (p.apvts, id::detector, "Peak: reads each peak, so it is quick and follows transients.\nRMS: reads the average over 10 ms, closer to what the ear hears and gentler on peaks."),
      lookahead (p.apvts, id::lookahead, "The sound is heard this long after the detector has seen it, so the gain is already down when a peak arrives (a fast attack no longer lets the first of it through).\n"
                                         "It is a delay: the host compensates it. Changing it while playing restarts the compressor (a short gap). Not used with Feedback."),
      topology (p.apvts, id::topology, "Feed-forward: the detector hears the input, so the gain is what the input asks for (the law as written).\n"
                                       "Feedback: it hears the sound after the gain, as many classic compressors do, so the same settings reduce less (4:1 gives 0.43 dB per dB over THRESH, not 0.75) "
                                       "and LOOK-AHEAD is not used. Changing it while playing restarts the compressor (a short gap)."),
      presetBox (p, p.programs.user, presets(), "Everything is set by a preset: what it does not list goes back to its default. LEVEL MATCH is kept."),
      autoRelease (p.apvts, id::autoRelease, "AUTO REL", "Program-dependent release: a short peak lets go quickly (50 ms), a long loud passage slowly (600 ms). RELEASE is not used."),
      autoMakeup (p.apvts, id::autoMakeup, "AUTO MAKEUP", "Adds what the compression takes from a signal at 0 dBFS, so a full-scale input is full scale out. MAKEUP adds to it."),
      key (p.apvts, id::external, "KEY", "The detector listens to the sidechain input (another track routed in the host) instead of this one. With nothing connected it listens to itself."),
      levelMatch (p.apvts, id::match, "LEVEL MATCH", "Takes the level the compressor and MAKEUP add or take away off again, slowly (about 0.6 s, within 12 dB), so an A/B is not decided by loudness: "
                                                     "a louder sound is heard as better. Kept by presets; while it is on the gain it applies is read out in the display."),
      undoButtons (p.apvts, *this),
      abButtons (p.ab),
      proc (p)
{
    setLookAndFeel (&look);
    deltaButton.setClickingTogglesState (true);
    deltaButton.setTooltip ("Listen to only what the compressor changes (output minus input). Not saved with the project, and it ends when the window closes.");
    deltaButton.onClick = [this] { proc.engine.delta = deltaButton.getToggleState(); };
    listenButton.setClickingTogglesState (true);
    listenButton.setTooltip ("Listen to what the detector hears: the key (this track, or the sidechain with KEY on) after SC HPF. Not saved with the project, and it ends when the window closes.");
    listenButton.onClick = [this] { proc.engine.scListen = listenButton.getToggleState(); };
    for (auto* c : std::initializer_list<juce::Component*> { &threshold, &ratio, &attack, &release, &hold, &knee, &makeup, &mix, &link, &hpf, &detector, &topology, &lookahead, &presetBox, &autoRelease, &autoMakeup, &key, &levelMatch, &deltaButton, &listenButton, &guideButton })
        addAndMakeVisible (*c);
    addAndMakeVisible (undoButtons);
    undoButtons.onUse = [this] { stopAutoThresh(); };
    addAndMakeVisible (abButtons);
    autoThreshButton.setTooltip ("Play the track: for four seconds this listens to the sound and sets a starting point from it: RATIO, ATTACK and RELEASE from how peaky it is, "
                                 "and THRESH so that the sound is turned down by about 3.5 dB on average (silence is not counted). All four change together, as one undo step. "
                                 "Every control stays editable, and UNDO takes all four back.");
    autoThreshButton.onClick = [this] { startAutoThresh(); };
    addAndMakeVisible (autoThreshButton);
    startTimerHz (kTimerHz);
    setSize (kWidth, kHeight);
}

HeraEditor::~HeraEditor()
{
    proc.engine.delta = false; // monitoring never outlives the window that asked for it
    proc.engine.scListen = false;
    proc.engine.autoThreshCancel(); // a listening that was going on ends with the window
    setLookAndFeel (nullptr);
}

void HeraEditor::resized()
{
    auto bounds = getLocalBounds().reduced (12, 0);
    auto header = bounds.removeFromTop (headerHeight).withTrimmedTop (8).withTrimmedBottom (8);
    nameplate = header.removeFromLeft (250);
    guideButton.setBounds (header.removeFromRight (64).withSizeKeepingCentre (64, 28));
    header.removeFromLeft (24);
    // UNDO / REDO and A / B in the top strip of the header, which the labels of the preset and look-ahead leave free.
    const auto strip = header.withHeight (16).translated (0, -6);
    undoButtons.setBounds (strip.getX(), strip.getY(), ui::UndoButtons::kWidth, strip.getHeight());
    abButtons.setBounds (strip.getX() + ui::UndoButtons::kWidth + 10, strip.getY(), ui::AbButtons::kWidth, strip.getHeight());
    auto headerRow = header.withTrimmedTop (28).withHeight (28);
    presetLabel = { headerRow.getX() + 2, headerRow.getY() - 15, 120, 12 };
    presetBox.setBounds (headerRow.removeFromLeft (176));
    headerRow.removeFromLeft (14);
    lookaheadLabel = { headerRow.getX() + 2, headerRow.getY() - 15, 120, 12 };
    lookahead.setBounds (headerRow.removeFromLeft (100));
    headerRow.removeFromLeft (14);
    latencyLabel = headerRow.removeFromLeft (100);
    headerRow.removeFromLeft (14);
    autoThreshButton.setBounds (headerRow.removeFromLeft (104).reduced (0, 3)); // AUTO THRESH: the header row has the room the latency label gave up

    bounds.removeFromTop (10);
    auto display = bounds.removeFromTop (displayHeight);
    curveArea = display.removeFromLeft (displayHeight);
    display.removeFromLeft (8);
    historyArea = display;
    bounds.removeFromTop (8);
    auto knobs = bounds.removeFromTop (cellHeight);
    for (auto* k : { &threshold, &ratio, &attack, &release, &hold, &knee, &makeup, &mix, &link, &hpf })
        k->setBounds (knobs.removeFromLeft (cellWidth));
    bounds.removeFromTop (8);
    auto row = bounds.removeFromTop (rowHeight).withTrimmedTop (4).withTrimmedBottom (4);
    detectorLabel = { row.getX() + 2, row.getY() - 11, 80, 10 };
    detector.setBounds (row.removeFromLeft (120));
    row.removeFromLeft (10);
    topologyLabel = { row.getX() + 2, row.getY() - 11, 80, 10 };
    topology.setBounds (row.removeFromLeft (120));
    row.removeFromLeft (14);
    autoRelease.setBounds (row.removeFromLeft (110));
    row.removeFromLeft (10);
    autoMakeup.setBounds (row.removeFromLeft (130));
    row.removeFromLeft (10);
    key.setBounds (row.removeFromLeft (90));
    row.removeFromLeft (10);
    levelMatch.setBounds (row.removeFromLeft (130));
    row.removeFromLeft (10);
    deltaButton.setBounds (row.removeFromLeft (70));
    row.removeFromLeft (8);
    listenButton.setBounds (row.removeFromLeft (96));
    noteStrip = bounds.withTrimmedTop (10).withHeight (ui::kNoteStripHeight);
}

AdviceInput HeraEditor::adviceInput() const
{
    AdviceInput in;
    in.params = readParams (proc.apvts);
    in.reductionDb = shownReduction;
    in.heldDb = heldReductionDb();
    in.sidechainConnected = proc.sidechainConnected.load (std::memory_order_relaxed);
    in.delta = proc.engine.delta.load();
    in.scListen = proc.engine.scListen.load();
    in.autoThreshAsked = autoAsked;
    in.autoThresh = autoAnswer;
    in.autoSet = autoSet;
    in.autoCrestDb = autoCrestDb;
    return in;
}

void HeraEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    hw::drawHeaderPlate (g, getLocalBounds().removeFromTop (headerHeight).toFloat());
    hw::drawNameplate (g, nameplate, gui::kProjectWord, gui::kPluginWord, "Compressor", inDb > -80.0f, 25.0f);
    ui::drawNoteStrip (g, noteStrip, adviceFor (adviceInput()));
    hw::drawLabel (g, "Detector", detectorLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Topology", topologyLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Preset", presetLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Look-ahead", lookaheadLabel, juce::Justification::left, colours::dim, 9.0f);
    const auto params = readParams (proc.apvts);
    const int latency = proc.engine.latencySamples.load();
    hw::drawLabel (g, latency == 0 ? juce::String ("No delay") : "Delay " + juce::String (1000.0 * latency / std::max (proc.getSampleRate(), 1.0), 1) + " ms", latencyLabel,
                   juce::Justification::centredLeft, colours::dim, 9.5f);

    // The transfer curve: input level across, output level up; the diagonal is "no compression".
    {
        const auto glass = curveArea.toFloat();
        hw::drawGlass (g, glass, 4.0f, colours::accent);
        const auto r = glass.reduced (30.0f, 18.0f);
        const auto xOf = [&] (float dbIn) { return r.getX() + r.getWidth() * (dbIn - gui::kCurveMinDb) / (gui::kCurveMaxDb - gui::kCurveMinDb); };
        const auto yOf = [&] (float dbOut) { return r.getBottom() - r.getHeight() * (dbOut - gui::kCurveMinDb) / (gui::kCurveMaxDb - gui::kCurveMinDb); };
        g.setFont (ui::lcdFont (9.5f));
        for (int d = -60; d <= 0; d += 12)
        {
            g.setColour (colours::glassGrid);
            g.drawVerticalLine ((int) xOf ((float) d), r.getY(), r.getBottom());
            g.drawHorizontalLine ((int) yOf ((float) d), r.getX(), r.getRight());
            g.setColour (colours::dim);
            g.drawText (juce::String (d), juce::Rectangle<float> (xOf ((float) d) - 14.0f, r.getBottom() + 3.0f, 28.0f, 11.0f), juce::Justification::centred);
        }
        g.setColour (colours::glassGrid.darker (0.30f));
        g.drawLine (xOf (gui::kCurveMinDb), yOf (gui::kCurveMinDb), xOf (gui::kCurveMaxDb), yOf (gui::kCurveMaxDb));
        // Where the compression starts: the knee band (THRESH plus or minus half the KNEE on the input) and THRESH itself, a line down and a line across the whole display.
        {
            const float t = (float) params.thresholdDb, half = 0.5f * (float) params.kneeDb;
            const float x0 = juce::jlimit (r.getX(), r.getRight(), xOf (t - half)), x1 = juce::jlimit (r.getX(), r.getRight(), xOf (t + half));
            g.setColour (colours::accent.withAlpha (0.10f));
            g.fillRect (juce::Rectangle<float> (x0, r.getY(), x1 - x0, r.getHeight()));
            g.setColour (colours::dim.withAlpha (0.6f));
            g.drawLine (xOf (t), r.getBottom(), xOf (t), r.getY(), 1.0f);
            g.drawLine (r.getX(), yOf (t), r.getRight(), yOf (t), 1.0f);
        }
        // In feedback the curve is the steady state of that topology (what the sound does), not the feed-forward law.
        const bool feedback = params.topology == Topology::feedback;
        const double makeupDb = params.makeupDb + (params.autoMakeup ? autoMakeupDb (params.thresholdDb, params.ratio, params.kneeDb, feedback) : 0.0);
        juce::Path curve;
        for (int i = 0; i <= 120; ++i)
        {
            const float dbIn = gui::kCurveMinDb + (gui::kCurveMaxDb - gui::kCurveMinDb) * (float) i / 120.0f;
            const float dbOut = juce::jlimit (gui::kCurveMinDb, gui::kCurveMaxDb, dbIn - (float) topologyReductionDb (dbIn, params.thresholdDb, params.ratio, params.kneeDb, feedback) + (float) makeupDb);
            i == 0 ? curve.startNewSubPath (xOf (dbIn), yOf (dbOut)) : curve.lineTo (xOf (dbIn), yOf (dbOut));
        }
        g.setColour (colours::highlight);
        g.strokePath (curve, juce::PathStrokeType (1.8f));
        if (inDb > gui::kCurveMinDb)
        {
            const float outDb = juce::jlimit (gui::kCurveMinDb, gui::kCurveMaxDb, inDb - shownReduction + (float) makeupDb);
            hw::drawLamp (g, { xOf (juce::jlimit (gui::kCurveMinDb, gui::kCurveMaxDb, inDb)), yOf (outDb) }, 5.0f, colours::accent, true);
        }
        hw::drawLabel (g, "IN (ACROSS) / OUT (UP), dB", { (int) glass.getX() + 8, (int) glass.getY() + 3, (int) glass.getWidth() - 16, 11 }, juce::Justification::left, colours::dim, 8.0f);
        hw::drawGlassOverlay (g, glass, 4.0f, false);
    }

    // The reduction of the last ten seconds, hanging from the top.
    {
        const auto glass = historyArea.toFloat();
        hw::drawGlass (g, glass, 4.0f, colours::highlight);
        const auto r = glass.reduced (40.0f, 18.0f).withTrimmedRight (86.0f);
        g.setFont (ui::lcdFont (10.0f));
        for (int d = 0; d <= (int) gui::kReductionRangeDb; d += 6)
        {
            const float y = r.getY() + r.getHeight() * (float) d / gui::kReductionRangeDb;
            g.setColour (colours::glassGrid);
            g.drawHorizontalLine ((int) y, r.getX(), r.getRight());
            g.setColour (colours::dim);
            g.drawText (d == 0 ? "0" : "-" + juce::String (d), juce::Rectangle<float> (glass.getX() + 6.0f, y - 7.0f, 28.0f, 14.0f), juce::Justification::centredRight);
        }
        juce::Path area;
        area.startNewSubPath (r.getX(), r.getY());
        for (int i = 0; i < kHistory; ++i)
            area.lineTo (r.getX() + r.getWidth() * (float) i / (float) (kHistory - 1), r.getY() + r.getHeight() * juce::jlimit (0.0f, 1.0f, history[(size_t) i] / gui::kReductionRangeDb));
        area.lineTo (r.getRight(), r.getY());
        area.closeSubPath();
        g.setColour (colours::highlight.withAlpha (0.35f));
        g.fillPath (area);
        g.setColour (colours::highlight);
        g.strokePath (area, juce::PathStrokeType (1.4f));
        g.setFont (ui::lcdFont (13.0f));
        g.drawText (shownReduction < 0.05f ? juce::String ("0.0 dB") : "-" + juce::String (shownReduction, 1) + " dB", juce::Rectangle<float> (r.getRight() + 6.0f, r.getY(), 80.0f, 16.0f),
                    juce::Justification::centredLeft);
        hw::drawLabel (g, "REDUCTION", { (int) r.getRight() + 8, (int) r.getY() + 16, 74, 12 }, juce::Justification::left, colours::dim, 8.5f);
        if (params.match) // what LEVEL MATCH is applying now
        {
            g.setColour (colours::highlight);
            g.setFont (ui::lcdFont (11.0f));
            g.drawText (juce::String (proc.engine.matchDb.load (std::memory_order_relaxed), 1) + " dB", juce::Rectangle<float> (r.getRight() + 6.0f, r.getY() + 40.0f, 80.0f, 14.0f), juce::Justification::centredLeft);
            hw::drawLabel (g, "LEVEL MATCH", { (int) r.getRight() + 8, (int) r.getY() + 54, 74, 12 }, juce::Justification::left, colours::dim, 8.5f);
        }
        hw::drawGlassOverlay (g, glass, 4.0f, false);
    }
}

void HeraEditor::timerCallback()
{
    // Up at once, down slowly, so a short reduction can be read.
    const float now = proc.engine.reductionMeter.exchange (0.0f);
    std::copy (history.begin() + 1, history.end(), history.begin());
    history.back() = now;
    shownReduction = now >= shownReduction ? now : std::max (now, shownReduction - gui::kReductionRangeDb / (float) kTimerHz);
    const float in = proc.engine.inPeak.exchange (0.0f);
    inDb = in > 1e-5f ? 20.0f * std::log10 (in) : -90.0f;
    presetBox.sync();
    deltaButton.setToggleState (proc.engine.delta.load(), juce::dontSendNotification);
    listenButton.setToggleState (proc.engine.scListen.load(), juce::dontSendNotification);
    if (proc.programs.user.loads() != autoLoads)
        stopAutoThresh();
    if (autoTicks > 0) // a listening: its answer when the engine says it is done, a timeout when no sound comes at all
    {
        if (proc.engine.autoThreshState() == Engine::AutoState::done)
            finishAutoThresh();
        else if (--autoTicks == 0)
        {
            proc.engine.autoThreshCancel();
            autoAnswer = hera::AutoThresh(); // silent: no audio arrived in the time the listening allows
            autoAsked = true;
            autoThreshButton.setButtonText ("NO AUDIO");
            autoStatusTicks = 3 * kTimerHz;
        }
    }
    else if (autoStatusTicks > 0 && --autoStatusTicks == 0)
        autoThreshButton.setButtonText ("AUTO SETUP");
    repaint();
}

// Listens to the sound: the engine collects its level for kAutoListenSeconds, and the timer takes the answer. The timeout is generous, since
// the sound may start a few seconds after the press.
void HeraEditor::startAutoThresh()
{
    if (autoTicks > 0)
        return; // already listening
    proc.engine.autoThreshStart();
    autoTicks = 20 * kTimerHz;
    autoLoads = proc.programs.user.loads();
    autoStatusTicks = 0;
    autoAsked = false;
    autoThreshButton.setButtonText ("LISTENING");
}

// A preset, the other A/B slot, a session, UNDO or REDO came while it listened: the answer belongs to settings that are gone.
void HeraEditor::stopAutoThresh()
{
    if (autoTicks <= 0)
        return;
    autoTicks = 0;
    proc.engine.autoThreshCancel();
    autoThreshButton.setButtonText ("STOPPED");
    autoStatusTicks = 3 * kTimerHz;
}

// The answer: RATIO, ATTACK, RELEASE and THRESH are set through the host's gestures, inside one undo step. Only the answer `set` moves them; the
// rest leave them all as they were. THRESH is answered for the RATIO the setup chose, so the 3.5 dB holds at the RATIO it is set with.
void HeraEditor::finishAutoThresh()
{
    autoTicks = 0;
    const auto p = readParams (proc.apvts);
    autoCrestDb = proc.engine.autoCrestDb();
    autoSet = hera::autoSetupFor (autoCrestDb);
    autoAnswer = proc.engine.autoThreshAnswer (autoSet.ratio, p.kneeDb, p.topology == Topology::feedback);
    proc.engine.autoThreshCancel();
    autoAsked = true;
    const char* text = "AUTO SETUP";
    switch (autoAnswer.result)
    {
        case hera::AutoThresh::Result::set:
        {
            ui::beginUndoStep (proc.apvts, "AUTO SETUP");
            const auto setPlain = [this] (const juce::String& pid, float value)
            {
                auto* param = proc.apvts.getParameter (pid);
                param->beginChangeGesture();
                param->setValueNotifyingHost (param->convertTo0to1 (value));
                param->endChangeGesture();
            };
            setPlain (id::ratio, autoSet.ratio);
            setPlain (id::attack, autoSet.attackMs);
            setPlain (id::release, autoSet.releaseMs);
            setPlain (id::threshold, autoAnswer.thresholdDb);
            text = "DONE";
            break;
        }
        case hera::AutoThresh::Result::silent: text = "NO AUDIO"; break;
        case hera::AutoThresh::Result::flat: text = "NO RATIO"; break;
        case hera::AutoThresh::Result::quiet: text = "TOO QUIET"; break;
    }
    autoThreshButton.setButtonText (text);
    autoStatusTicks = 3 * kTimerHz;
}
