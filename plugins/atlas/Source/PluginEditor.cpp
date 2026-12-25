// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The editor: its layout, and what each control is bound to.

#include "PluginEditor.h"

#include <pantheon/ui/Aspect.h>

using namespace atlas;
namespace hw = ui::hw;

namespace
{
constexpr int headerHeight = 84;
constexpr int stripHeight = 620; // the seven knobs are three across and three down (the display gives up the third row)
constexpr int toolbarHeight = 26;
constexpr int stripGap = 8;
constexpr int stripWidth = 264;
constexpr int cellHeight = 104; // a knob: name, knob, read-out
constexpr int kTimerHz = 30;
constexpr int kWidth = 24 + kBands * stripWidth + (kBands - 1) * stripGap, kHeight = ui::editorHeightFor (kWidth); // 16:10, the kit's shape (1648 x 1030)
constexpr int viewHeight = kHeight - (headerHeight + 10 + 8 + toolbarHeight + 8 + stripHeight + 6 + ui::kNoteStripHeight + 12); // the display takes what the rest leaves

juce::String hzName (double hz) { return hz < 1000.0 ? juce::String (juce::roundToInt (hz)) + " Hz" : juce::String (hz / 1000.0, hz < 10000.0 ? 1 : 0) + " kHz"; }
}

AtlasEditor::Strip::Strip (AtlasProcessor& p, int band)
    : on (p.apvts, bandIds (band).on, "ON", "This band's compressor. Off: the band passes as it is."),
      match (p.apvts, bandIds (band).match, "MATCH", "Gain match: brings the band back to the loudness it had before its compressor, so the band is not judged by "
                                                      "being quieter. Slow, and never more than 12 dB. MAKEUP adds to it."),
      autoThr (p.apvts, bandIds (band).autoThreshold, "AUTO T",
               "Automatic threshold. On: THRESH is how far under the band's own slow level (its last few seconds) the threshold sits, so the same amount of "
               "compression stays when the part gets louder or quieter. Set THRESH under 0 dB: -6 dB is a light touch. The histogram's line shows where the threshold is now."),
      autoRel (p.apvts, bandIds (band).autoRelease, "AUTO R",
               "Automatic release. On: RELEASE is the middle of a range. A hit is let go at a quarter of it, a stretch that keeps the gain down for long at two and a half "
               "times it, so the gain does not pump between peaks. It does not change the attack."),
      channels (p.apvts, bandIds (band).channels,
                "What the band's compressor works on.\nStereo: left and right with one gain, so the image does not move.\nL/R: left and right, each with its own gain.\n"
                "M/S: the centre and the sides, each with its own gain.\nLeft / Right / Mid / Side: that one only; the rest of the band is untouched."),
      listen (p.apvts, bandIds (band).listen,
              "What this band's compressor listens to.\nSelf: the band itself.\nSidechain: the same band of the sidechain input (another track, routed in the host), so that "
              "track decides when this band is turned down. With no sidechain connected it listens to itself."),
      direction (p.apvts, bandIds (band).direction,
                 "Downward: turns the band down while it is over THRESH (an ordinary compressor).\nUpward: lifts the band while it is under THRESH, by (1 - 1 / ratio) dB for every dB it is "
                 "under, up to 12 dB, and leaves what is more than 30 dB under it alone (noise, silence). ATTACK is how fast the lift gives way to a louder band; RELEASE how "
                 "fast it comes back. It makes what is there louder; it cannot add what is missing."),
      threshold (p.apvts, bandIds (band).threshold, "THRESH", "The level (peak, in dB) of the band above which it is turned down. KNEE is how gradually it bends there.", ui::Knob::Layout::below),
      ratio (p.apvts, bandIds (band).ratio, "RATIO", "How many dB the band has to rise past the threshold for 1 dB more to come out.", ui::Knob::Layout::below),
      attack (p.apvts, bandIds (band).attack, "ATTACK", "How fast the gain goes down.", ui::Knob::Layout::below),
      release (p.apvts, bandIds (band).release, "RELEASE", "How fast the gain comes back.", ui::Knob::Layout::below),
      makeup (p.apvts, bandIds (band).makeup, "MAKEUP", "Gain after the band's compressor.", ui::Knob::Layout::below),
      knee (p.apvts, bandIds (band).knee, "KNEE",
            "The width of the soft knee, in dB, centred on THRESH: the gain comes in across it instead of all at once at THRESH. 0 is a hard knee (nothing under "
            "THRESH, the full RATIO over it); 6 dB is the default. Wider is gentler. An upward band bends its lift the same way.",
            ui::Knob::Layout::below)
{
    if (band < kCrossovers)
        crossover = std::make_unique<ui::Knob> (p.apvts, id::crossover[(size_t) band], "XOVER",
                                                "Where this band ends and the next begins (also: drag the edge on the display). The edges keep their order.",
                                                ui::Knob::Layout::below);
    solo.setTooltip ("Solo this band. Click more bands to hear them together; any combination adds up flat. Not saved with the session.");
    delta.setTooltip ("Listen to only what this band's compressor changes (its output minus its input). Not saved with the session.");
    learn.setTooltip ("Listens to this band for four seconds of audio and sets THRESH, RATIO, ATTACK and RELEASE from what it hears (switches the band on): THRESH under the loud "
                      "part, RATIO from how far the level swings, ATTACK and RELEASE from how fast it rises and dies away. Play a typical stretch, with its loudest part.");
    toAll.setTooltip ("Copies this band's THRESH, RATIO, ATTACK and RELEASE to every other band.");
    toAll.onClick = [&p, band] { ui::beginUndoStep (p.apvts, "TO ALL"); copyDynamicsToAll (p.apvts, band); };
    histogramArea.setTooltip ("How often the band's level was in each dB lately, and where the threshold is. Click to start it again.");
    histogramArea.onClick = [this, &p, band]
    {
        shownLevels.fill (0.0f);
        for (auto& bin : p.engine.histogram[(size_t) band])
            bin.store (0u);
    };
    auto& monitor = p.engine.monitor;
    solo.onClick = [&monitor, band] { monitor.solo ^= 1u << band; };
    delta.onClick = [&monitor, band] { monitor.delta ^= 1u << band; };
}

AtlasEditor::AtlasEditor (AtlasProcessor& p)
    : AudioProcessorEditor (&p), view (p), proc (p),
      phaseBox (p.apvts, id::phase, "ZERO LATENCY: the bands are split by minimum-phase crossovers, the way an analogue one does: no delay, and the phase turns "
                                    "around each edge.\nLINEAR: the same bands with no phase shift at all, so what the compressors do not touch is the input, only later; "
                                    "the whole sound is delayed (the host compensates)."),
      oversamplingBox (p.apvts, id::oversampling, "Runs the compressors at 2 or 4 times the sample rate, so a fast gain on high notes does not fold back as "
                                                   "false tones. Adds a short delay (the host compensates) and processor load."),
      lookaheadBox (p.apvts, id::lookahead,
                    "The compressors read the sound this long before it is heard, so a fast peak is already being turned down when it arrives: set it "
                    "to about the ATTACK time. The whole sound is delayed by it (the host compensates). Changing it while playing restarts the bands."),
      presetBox (p, p.programs.user, presets(), "The thresholds suit a master around -14 LUFS, so set THRESH where each band's meter first moves. Phase, oversampling, look-ahead, output and mix are kept."),
      undoButtons (p.apvts, *this),
      abButtons (p.ab),
      outKnob (p.apvts, id::out, "OUTPUT", "Output gain, after everything."),
      mixKnob (p.apvts, id::mix, "MIX", "Dry / wet: how much of what the compressors do is heard. 100 % is the compressed sound; lower mixes in the untouched bands "
                                          "(parallel compression). The bands are aligned, so it does not comb.")
{
    setLookAndFeel (&look);
    for (int b = 0; b < kBands; ++b)
    {
        auto& s = *(strips[(size_t) b] = std::make_unique<Strip> (p, b));
        for (auto* c : s.components())
            addChildComponent (*c);
        s.learn.onClick = [this, b] { view.learnBand (b); };
    }
    addAndMakeVisible (view);
    undoButtons.onUse = [this] { view.stopMeasuring(); };
    view.onLayoutChanged = [this] { layoutStrips(); };
    clearButton.setTooltip ("End every solo and delta: all six bands, as they come out.");
    clearButton.onClick = [this] { proc.engine.monitor.solo = 0u; proc.engine.monitor.delta = 0u; };
    learnAllButton.setTooltip ("Listens to every band at once for four seconds of audio and sets THRESH, RATIO, ATTACK and RELEASE of each from what it hears. "
                               "Then listens to four more seconds with those settings and sets OUTPUT so the output is as loud as the input (A/B at equal loudness). "
                               "Play a typical stretch, with its loudest part. A band that heard nothing is left as it was.");
    targetButton.setTooltip ("Like LEARN ALL, and also compares the bands with a spectrum shape copied from Themis (Copy EQ; copy first, then press this): a band that stands out of the "
                             "shape gets a lower THRESH, by how far, at most 12 dB. A starting point: a band's level and a curve are measured differently.");
    learnAllButton.onClick = [this] { learnedAll = true; repaint(); view.learnAll(); };
    targetButton.onClick = [this] { useTarget (juce::SystemClipboard::getTextFromClipboard()); };
    for (auto* c : std::initializer_list<juce::Component*> { &phaseBox, &oversamplingBox, &lookaheadBox, &presetBox, &outKnob, &mixKnob, &clearButton, &guideButton, &learnAllButton, &targetButton, &undoButtons, &abButtons })
        addAndMakeVisible (*c);

    startTimerHz (kTimerHz);
    setSize (kWidth, kHeight);
}

AtlasEditor::~AtlasEditor()
{
    // Monitoring never outlives the window that asked for it.
    proc.engine.monitor.solo = 0u;
    proc.engine.monitor.delta = 0u;
    setLookAndFeel (nullptr);
}

void AtlasEditor::resized()
{
    auto bounds = getLocalBounds().reduced (12, 0);
    auto header = bounds.removeFromTop (headerHeight).withTrimmedTop (8).withTrimmedBottom (8);
    nameplate = header.removeFromLeft (250);
    header.removeFromLeft (24);
    outKnob.setBounds (header.removeFromRight (140).withSizeKeepingCentre (140, 52));
    header.removeFromRight (6);
    mixKnob.setBounds (header.removeFromRight (126).withSizeKeepingCentre (126, 52));
    header.removeFromRight (12);
    // UNDO / REDO and A / B in the top strip of the header, which the labels of the boxes leave free.
    const auto strip = header.withHeight (16).translated (0, -6);
    undoButtons.setBounds (strip.getX(), strip.getY(), ui::UndoButtons::kWidth, strip.getHeight());
    abButtons.setBounds (strip.getX() + ui::UndoButtons::kWidth + 10, strip.getY(), ui::AbButtons::kWidth, strip.getHeight());
    auto row = header.withTrimmedTop (28).withHeight (28);
    phaseLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    phaseBox.setBounds (row.removeFromLeft (112));
    row.removeFromLeft (10);
    oversamplingLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    oversamplingBox.setBounds (row.removeFromLeft (72));
    row.removeFromLeft (10);
    lookaheadLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    lookaheadBox.setBounds (row.removeFromLeft (72));
    row.removeFromLeft (10);
    presetLabel = { row.getX() + 2, row.getY() - 15, 120, 12 };
    presetBox.setBounds (row.removeFromLeft (110));
    row.removeFromLeft (10);
    latencyLabel = row.removeFromLeft (76);
    clearButton.setBounds (row.removeFromRight (88));
    row.removeFromRight (8);
    guideButton.setBounds (row.removeFromRight (58));

    bounds.removeFromTop (10);
    view.setBounds (bounds.removeFromTop (viewHeight));
    bounds.removeFromTop (8);
    toolbar = bounds.removeFromTop (toolbarHeight);
    learnAllButton.setBounds (toolbar.removeFromLeft (96));
    toolbar.removeFromLeft (8);
    targetButton.setBounds (toolbar.removeFromLeft (80));
    toolbar.removeFromLeft (14);
    bounds.removeFromTop (8);
    stripArea = bounds.removeFromTop (stripHeight);
    noteStrip = bounds.withTrimmedTop (6).withHeight (ui::kNoteStripHeight);
    layoutStrips();
}

AdviceInput AtlasEditor::adviceInput() const
{
    const auto l = layoutOf (proc.apvts);
    const auto params = readParams (proc.apvts);
    AdviceInput in;
    for (int band = 0; band < l.numBands; ++band)
    {
        const int slot = l.slot[(size_t) band];
        in.bands.push_back ({ band + 1, l.edgeHz[(size_t) band], l.edgeHz[(size_t) (band + 1)], params.bands[(size_t) slot],
                              (double) strips[(size_t) slot]->shownReduction });
    }
    in.delta = proc.engine.monitor.delta.load() != 0u;
    in.solo = proc.engine.monitor.solo.load() != 0u;
    in.phase = params.phase;
    in.latencyMs = 1000.0 * proc.engine.latencySamples.load() / std::max (proc.getSampleRate(), 1.0);
    in.lookaheadMs = kLookaheadMs[(size_t) params.lookahead];
    in.sidechainConnected = proc.sidechainConnected.load (std::memory_order_relaxed);
    in.learnedAll = learnedAll;
    in.restored = proc.restored;
    return in;
}

int AtlasEditor::layoutSignature() const
{
    const auto l = layoutOf (proc.apvts);
    int signature = l.numBands;
    for (int b = 0; b < l.numBands; ++b)
        signature = signature * 7 + l.slot[(size_t) b];
    return signature;
}

// One strip for each band there is, from the left, in the order of the spectrum.
void AtlasEditor::layoutStrips()
{
    shownLayout = layoutSignature();
    const auto l = layoutOf (proc.apvts);
    unsigned present = 0u;
    for (int b = 0; b < l.numBands; ++b)
        present |= 1u << l.slot[(size_t) b];
    proc.engine.monitor.solo &= present; // UNDO or a preset took a soloed band away: its solo would mute the others with no button lit
    proc.engine.monitor.delta &= present;
    for (auto& strip : strips)
    {
        strip->bounds = {};
        for (auto* c : strip->components())
            c->setVisible (false);
    }
    auto area = stripArea;
    for (int b = 0; b < l.numBands; ++b)
    {
        auto& s = *strips[(size_t) l.slot[(size_t) b]];
        s.bounds = area.removeFromLeft (stripWidth);
        area.removeFromLeft (stripGap);
        auto r = s.bounds.reduced (10, 0).withTrimmedTop (32);
        const auto pair = [&r] (juce::Component& a, juce::Component& b2)
        {
            auto line = r.removeFromTop (22);
            a.setBounds (line.removeFromLeft ((line.getWidth() - 6) / 2));
            b2.setBounds (line.withTrimmedLeft (6));
            r.removeFromTop (6);
        };
        pair (s.on, s.match);
        pair (s.solo, s.delta);
        pair (s.learn, s.toAll);
        pair (s.autoThr, s.autoRel);
        s.channels.setBounds (r.removeFromTop (24));
        r.removeFromTop (6);
        s.listen.setBounds (r.removeFromTop (24));
        r.removeFromTop (6);
        s.direction.setBounds (r.removeFromTop (24));
        r.removeFromTop (8);
        s.meter = r.removeFromTop (24);
        r.removeFromTop (6);
        s.histogram = r.removeFromTop (36);
        s.histogramArea.setBounds (s.histogram);
        r.removeFromTop (6);
        const int cell = r.getWidth() / 3;
        // The edge knob belongs to the strip only while the split above the band is the strip's own (the editor keeps it so).
        ui::Knob* knobs[] = { &s.threshold, &s.ratio, &s.attack, &s.release, &s.makeup, l.splitAbove[(size_t) b] == l.slot[(size_t) b] ? s.crossover.get() : nullptr, &s.knee };
        for (auto* c : s.components())
            c->setVisible (c != s.crossover.get());
        for (int k = 0; k < 7; ++k)
            if (knobs[k] != nullptr)
            {
                knobs[k]->setVisible (true);
                knobs[k]->setBounds (r.getX() + cell * (k % 3), r.getY() + cellHeight * (k / 3), cell, cellHeight);
            }
    }
    repaint();
}

void AtlasEditor::paint (juce::Graphics& g)
{
    g.fillAll (colours::background);
    hw::drawHeaderPlate (g, getLocalBounds().removeFromTop (headerHeight).toFloat());
    hw::drawNameplate (g, nameplate, gui::kProjectWord, gui::kPluginWord, "Multiband compressor", inLevel > 0.001f, 25.0f);
    hw::drawLabel (g, "Phase", phaseLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Oversampling", oversamplingLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Look-ahead", lookaheadLabel, juce::Justification::left, colours::dim, 9.0f);
    hw::drawLabel (g, "Preset", presetLabel, juce::Justification::left, colours::dim, 9.0f);
    const int latency = proc.engine.latencySamples.load();
    hw::drawLabel (g, latency == 0 ? juce::String ("No delay") : "Delay " + juce::String (1000.0 * latency / std::max (proc.getSampleRate(), 1.0), 1) + " ms",
                   latencyLabel, juce::Justification::centredLeft, colours::dim, 9.5f);

    hw::drawLabel (g, "Sets THRESH, RATIO, ATTACK and RELEASE of every band from four seconds of what plays. TARGET also compares with a curve copied from Themis.",
                   toolbar, juce::Justification::centredLeft, colours::dim, 9.0f);
    ui::drawNoteStrip (g, noteStrip, adviceFor (adviceInput()));

    const unsigned solo = proc.engine.monitor.solo.load(), delta = proc.engine.monitor.delta.load();
    const auto l = layoutOf (proc.apvts);
    if (l.numBands < kBands)
        hw::drawLabel (g, "Double-click the display to split a band", stripArea.withTrimmedLeft (l.numBands * (stripWidth + stripGap)).reduced (12, 0).removeFromTop (40),
                       juce::Justification::centredLeft, colours::dim, 9.5f);
    for (int band = 0; band < l.numBands; ++band)
    {
        const int b = l.slot[(size_t) band];
        const auto& s = *strips[(size_t) b];
        hw::drawModule (g, s.bounds.toFloat());
        const bool heard = solo == 0u || (solo & (1u << b)) != 0u;
        const std::pair<double, double> range { l.edgeHz[(size_t) band], l.edgeHz[(size_t) (band + 1)] };
        hw::drawLabel (g, "Band " + juce::String (band + 1), { s.bounds.getX() + 16, s.bounds.getY() + 10, 90, 14 }, juce::Justification::left,
                       heard ? colours::highlight : colours::dim, 10.5f);
        hw::drawLabel (g, hzName (range.first) + " - " + hzName (range.second), { s.bounds.getRight() - 116, s.bounds.getY() + 10, 100, 14 },
                       juce::Justification::right, colours::dim, 8.5f);

        // The reduction meter: a bar that grows from the right, and the number.
        const auto m = s.meter.toFloat();
        hw::drawGlass (g, m, 3.0f, colours::highlight);
        const float share = juce::jlimit (0.0f, 1.0f, std::fabs (s.shownReduction) / gui::kMeterRangeDb);
        g.setColour ((s.shownReduction < 0.0f ? colours::accent : colours::highlight).withAlpha (0.55f)); // mauve: lifting
        const auto bar = m.reduced (3.0f).withTrimmedLeft (m.getWidth() * 0.55f); // the left of the window is the read-out's
        g.fillRect (bar.withTrimmedLeft (bar.getWidth() * (1.0f - share)));
        g.setFont (ui::lcdFont (11.5f));
        g.setColour (colours::highlight);
        juce::String text = std::fabs (s.shownReduction) < 0.05f ? juce::String ("0.0 dB")
                                                                  : (s.shownReduction > 0.0f ? "-" : "+") + juce::String (std::fabs (s.shownReduction), 1) + " dB";
        if ((delta & (1u << b)) != 0u)
            text = "DELTA  " + text;
        else if (const float matched = proc.engine.matchMeter[(size_t) b].load(); std::fabs (matched) > 0.05f)
            text << "   M " << (matched > 0.0f ? "+" : "") << juce::String (matched, 1);
        g.drawText (text, s.meter.reduced (8, 0), juce::Justification::centredLeft);
        hw::drawGlassOverlay (g, m, 3.0f, false);

        // Where the band's level has been (1 dB bins, -60 to 0, the knob's own range) and where the threshold is: the line is mauve when AUTO T moves it.
        const auto h = s.histogram.toFloat();
        hw::drawGlass (g, h, 3.0f, colours::highlight);
        const auto plot = h.reduced (3.0f);
        float most = 1.0e-6f;
        for (float v : s.shownLevels)
            most = std::max (most, v);
        const float binWidth = plot.getWidth() / (float) Engine::kHistogramBins;
        g.setColour (colours::highlight.withAlpha (0.55f));
        for (int k = 0; k < Engine::kHistogramBins; ++k)
        {
            const float height = std::pow (s.shownLevels[(size_t) k] / most, 0.6f) * plot.getHeight();
            if (height > 0.5f)
                g.fillRect (plot.getX() + binWidth * (float) k, plot.getBottom() - height, std::max (binWidth - 0.5f, 1.0f), height);
        }
        const float thresholdDb = proc.engine.thresholdMeter[(size_t) b].load();
        const float lineX = plot.getX() + plot.getWidth() * juce::jlimit (0.0f, 1.0f, (thresholdDb - (float) Engine::kHistogramLowDb) / (float) -Engine::kHistogramLowDb);
        g.setColour ((readParams (proc.apvts).bands[(size_t) b].autoThreshold ? colours::accent : colours::text).withAlpha (0.95f));
        g.fillRect (lineX - 0.75f, plot.getY(), 1.5f, plot.getHeight());
        hw::drawLabel (g, "-60", { s.histogram.getX() + 4, s.histogram.getBottom() - 12, 24, 10 }, juce::Justification::left, colours::dim, 7.5f);
        hw::drawLabel (g, "0 dB", { s.histogram.getRight() - 30, s.histogram.getBottom() - 12, 26, 10 }, juce::Justification::right, colours::dim, 7.5f);
    }
}

void AtlasEditor::timerCallback()
{
    const unsigned solo = proc.engine.monitor.solo.load(), delta = proc.engine.monitor.delta.load();
    for (int b = 0; b < kBands; ++b)
    {
        auto& s = *strips[(size_t) b];
        s.solo.setToggleState ((solo & (1u << b)) != 0u, juce::dontSendNotification);
        s.delta.setToggleState ((delta & (1u << b)) != 0u, juce::dontSendNotification);
        s.learn.setToggleState (view.isLearning (b), juce::dontSendNotification);
        for (int k = 0; k < Engine::kHistogramBins; ++k) // gathered over about ten seconds
            s.shownLevels[(size_t) k] = s.shownLevels[(size_t) k] * 0.997f + (float) proc.engine.histogram[(size_t) b][(size_t) k].exchange (0u);
        // Up at once, down slowly, so a short reduction can be read.
        const float now = proc.engine.reductionMeter[(size_t) b].load();
        const float fall = gui::kMeterRangeDb / (float) kTimerHz;
        s.shownReduction = std::fabs (now) >= std::fabs (s.shownReduction) ? now : s.shownReduction + juce::jlimit (-fall, fall, now - s.shownReduction);
    }
    presetBox.sync();
    if (layoutSignature() != shownLayout) // a host or a preset changed the splits
        layoutStrips();
    view.tick (1.0f / (float) kTimerHz);
    inLevel = proc.engine.inPeak.exchange (0.0f);
    proc.engine.outPeak.store (0.0f);
    repaint();
}

bool AtlasEditor::useTarget (const juce::String& clipboardText)
{
    std::vector<pdsp::LinkBand> ignored;
    pdsp::LinkCurve curve;
    if (pdsp::link::decode (clipboardText.toStdString(), ignored, &curve) && curve.valid())
    {
        view.learnAll (&curve);
        return true;
    }
    view.say ("The clipboard holds no curve: copy one from Themis (Copy EQ), then press TARGET.");
    return false;
}
