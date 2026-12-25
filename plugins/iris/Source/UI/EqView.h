// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// The equaliser's display, declared here; its painting, input, analyser, reference and masking are in the EqView*.cpp files beside it.

#pragma once

#include "../DSP/Engine.h"
#include "../Parameters.h"
#include "IrisUi.h"

#include <juce_gui_basics/juce_gui_basics.h>
#include <pantheon/dsp/SpectrumAnalyzer.h>
#include <pantheon/ui/FreqAxis.h>

#include "../DSP/Masking.h"
#include "../DSP/Peers.h"
#include "../DSP/ReferenceMatch.h"
#include "../DSP/ResonanceFinder.h"

namespace iris::gui
{
using FreqAxis = ui::FreqAxis;

// The equaliser's display. Behind: the spectrum before (dim) and after (ink) the equaliser. Over it: the curve each channel
// ends up with, one node per band, and along the bottom the six frequency regions, each a button that solos that part of the
// spectrum (and a handle between two of them that moves the crossover).
//
// Bands are made and edited here: double-click empty space to add a bell, drag a node (frequency across, gain up and down;
// Shift for fine), turn the wheel over a node for Q, right-click a node for its menu. A dynamic band shows its range as a bar
// from its resting gain, and a lit tick where the dynamics have moved it to.
//
// Curves: bands on Stereo shape both channels; Left, Right, Mid and Side shape only theirs. The display draws one curve for
// each channel that has a band of its own (Left, Right, Mid, Side), and a single curve when every band is on Stereo.
class EqView : public juce::Component, public juce::SettableTooltipClient, private juce::Timer
{
public:
    EqView (Engine& e, juce::AudioProcessorValueTreeState& s, const double& sampleRateRef)
        : engine (e), apvts (s), sampleRate (sampleRateRef)
    {
        resonances.reset();
        loadFromState();

        setTooltip ("Double-click to add a band. Drag a node to set its frequency and gain (Shift = fine), turn the wheel over it for Q; double-click it to reset gain and Q. "
                    "Right-click a node for its menu. The strip along the bottom solos a part of the spectrum.");
        setWantsKeyboardFocus (true);
        startTimerHz (30);
    }

    std::function<void (int)> onSelectionChanged;

    juce::String getTooltip() override
    {
        if (const int r = resonanceAt (hover); r >= 0)
            return resonanceTooltip (r);
        if (const int c = clashLabelAt (hover); c >= 0)
            return clashTooltip (c);
        return juce::SettableTooltipClient::getTooltip();
    }

    // The tap that carries the sidechain input (another track) for the masking view; nullptr = none.
    // `connected` is the processor's flag that the host handed the last block a sidechain (nullptr = unknown, treated as not connected).
    void setSidechain (pdsp::StereoTap* tap, const std::atomic<bool>* connected = nullptr)
    {
        sidechain = tap;
        sidechainConnected = connected;
    }

    // The other Iris instances in the host (DSP/Peers.h): the masking view can listen to one of them instead of the sidechain input.
    // The choice is the label of the instance, kept in the project like the display settings; "" is the sidechain input.
    void setPeers (iris::Peer* self)
    {
        selfPeer = self;
        listener = self != nullptr ? std::make_unique<iris::PeerListener> (*self) : nullptr;
    }

    juce::String maskSource() const { return apvts.state.getProperty (maskSourceKey).toString(); }

    void setMaskSource (const juce::String& label);

    // What the masking view is doing, in words (empty when it has nothing to say): shown as a pill at the bottom left of the display, and
    // a click on it opens the list of what to mask against. `help` also answers when nothing to mask against is there, which is otherwise
    // silent (or a hint that other instances exist) so that a plugin used on its own shows nothing.
    juce::String maskingStatus (bool help = false) const;
    const std::vector<MaskingMeter::Clash>& currentClashes() const noexcept { return clashes; }

    // The resonances found so far (for the snapshot and the checks).
    const std::vector<ResonanceFinder::Resonance>& currentResonances() const noexcept { return found; }

    // ---- reference ------------------------------------------------------------------------------
    // A reference is the long-term shape of another track (learned while it plays through Iris, or pasted from Themis' Copy EQ). It
    // is drawn behind the spectrum, levelled to this track's average, and MATCH adds the bands that bring this track's shape to it.
    // The display averages what goes into Iris on its timer, so these need the editor open and some seconds of audio.
    bool isLearning() const noexcept { return learning; }
    double learnedSeconds() const noexcept { return learnProfile.seconds(); }
    bool hasReference() const noexcept { return haveReference; }
    bool hasAverage() const noexcept { return liveProfile.hasData(); }
    const juce::String& message() const noexcept { return note; }

    // First press starts learning from what plays now, the second keeps it as the reference.
    void toggleLearning();

    void clearReference();

    // Takes the curve another plugin copied along with its bands. False when the text holds none.
    // An undo step of its own, unless it belongs to the one that is open (PASTE, which sets bands too).
    bool pasteReference (const juce::String& text, bool ownStep = true);

    void restartAverage()
    {
        liveProfile.reset();
        flash ("AVERAGE RESTARTED: play the track");
    }

    // The bands that bring this track's average shape to the reference, in free slots (what the stereo bands already on do is
    // counted). Returns the slots used; empty with a message when there is nothing to do.
    std::vector<int> matchToReference();

    int getSelectedBand() const noexcept { return selected; }

    void setSelectedBand (int band)
    {
        band = juce::jlimit (0, maxBands - 1, band);
        if (band == selected)
            return;
        selected = band;
        repaint();
        if (onSelectionChanged)
            onSelectionChanged (band);
    }

    // ---- monitoring -----------------------------------------------------------------------------
    // Solos a band in one of its two ways, or releases it if that is what is already soloed.
    void toggleBandSolo (int band, SoloKind kind)
    {
        auto& m = engine.monitor;
        if (m.soloBand.load() == band && m.soloKind.load() == (int) kind)
            m.soloBand = -1;
        else
        {
            m.soloKind = (int) kind;
            m.soloBand = band;
        }
        repaint();
    }

    void toggleRegion (int region, bool exclusive = false)
    {
        auto& m = engine.monitor;
        const unsigned bit = 1u << region;
        m.regions = exclusive ? (m.regions.load() == bit ? 0u : bit) : (m.regions.load() ^ bit);
        repaint();
    }

    void clearSolos()
    {
        engine.monitor.soloBand = -1;
        engine.monitor.regions = 0u;
        repaint();
    }

    bool anySolo() const { return engine.monitor.soloBand.load() >= 0 || engine.monitor.regions.load() != 0; }

    // ---- painting -------------------------------------------------------------------------------
    void paint (juce::Graphics& g) override;

    void mouseMove (const juce::MouseEvent& e) override;

    void mouseExit (const juce::MouseEvent&) override;

    // Delete / Backspace removes the selected band (and a solo on it), then selects the next band that is on, wrapping round.
    // A text field that has the focus keeps the keys.
    bool keyPressed (const juce::KeyPress& key) override;

    void mouseDown (const juce::MouseEvent& e) override;

    void mouseDrag (const juce::MouseEvent& e) override;

    void mouseUp (const juce::MouseEvent&) override;

    void mouseDoubleClick (const juce::MouseEvent& e) override;

    void mouseWheelMove (const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override;

private:
    static constexpr float stripHeight = 24.0f, nodeRadius = 8.0f;

    // One analyzer or display setting, persisted as a property on the plugin state.
    struct Setting
    {
        struct Option { const char* label; float value; };

        const char* title;
        const char* property;
        std::vector<Option> options;
        int selected;
        int standard = selected; // what a session that has no value for it opens with

        void load (const juce::ValueTree& state)
        {
            selected = standard;
            const float stored = state.getProperty (property, options[(size_t) standard].value);
            for (size_t i = 0; i < options.size(); ++i)
                if (std::fabs (options[i].value - stored) < 1.0e-4f)
                    selected = (int) i;
        }

        float value() const { return options[(size_t) selected].value; }
    };

    struct Drag
    {
        enum Kind { none, node, boundary } kind = none;
        int index = -1;
        juce::RangedAudioParameter *freq = nullptr, *gain = nullptr, *param = nullptr;
        double startFreq = 0.0, startGain = 0.0;
        juce::Point<float> start;
    } drag;

    // ---- geometry -------------------------------------------------------------------------------
    juce::Rectangle<float> contentArea() const { return getLocalBounds().toFloat().reduced (6.0f, 6.0f); }
    juce::Rectangle<float> plotArea() const { return contentArea().withTrimmedBottom (stripHeight + 4.0f); }
    juce::Rectangle<float> stripArea() const { return contentArea().removeFromBottom (stripHeight); }
    juce::Rectangle<float> pillArea() const { return { plotArea().getX() + 6.0f, plotArea().getY() + 5.0f, 400.0f, 18.0f }; }

    float xOf (float hz) const
    {
        const auto r = plotArea();
        return r.getX() + FreqAxis::toNormalised (hz) * r.getWidth();
    }

    float xNormalised (float x) const
    {
        const auto r = plotArea();
        return juce::jlimit (0.0f, 1.0f, (x - r.getX()) / r.getWidth());
    }

    float gainY (double db) const
    {
        const auto r = plotArea();
        const float scale = gainScale.value();
        return r.getCentreY() - (float) juce::jlimit ((double) -scale, (double) scale, db) / scale * r.getHeight() * 0.5f;
    }

    float spectrumY (float db) const
    {
        const auto r = plotArea();
        const float range = spectrumRange.value();
        const float t = (juce::jlimit (topDb - range, topDb, db) - (topDb - range)) / range;
        return r.getY() + (1.0f - t) * r.getHeight();
    }

    std::array<double, numCrossovers> crossovers() const
    {
        std::array<double, numCrossovers> xo {};
        for (int k = 0; k < numCrossovers; ++k)
            xo[(size_t) k] = apvts.getRawParameterValue (id::crossover[(size_t) k])->load();
        for (int k = 1; k < numCrossovers; ++k)
            xo[(size_t) k] = std::max (xo[(size_t) k], xo[(size_t) k - 1] * 1.2); // the same order the engine puts them in
        return xo;
    }

    juce::Point<float> nodePosition (const BandParams& b) const
    {
        return { xOf ((float) b.freq), hasGain (b.type) ? gainY (b.gainDb) : plotArea().getCentreY() };
    }

    // The band under a point; of nodes on top of each other, the selected one wins, else the one drawn last.
    int nodeAt (juce::Point<float> at) const;

    int regionAt (float x) const;

    // The handle between two regions that is within reach of x, or -1.
    int boundaryAt (float x) const;

    // ---- drawing --------------------------------------------------------------------------------
    void drawGrid (juce::Graphics& g, juce::Rectangle<float> plot) const;

    void drawAxisLabels (juce::Graphics& g, juce::Rectangle<float> plot) const;

    void drawTrace (juce::Graphics& g, juce::Rectangle<float> plot, const pdsp::SpectrumAnalyzer& analyzer, juce::Colour line, juce::Colour fill) const;

    // Soloed regions are lit and the rest are dimmed, so the part of the spectrum being listened to is plain to see.
    void drawRegionShading (juce::Graphics& g, juce::Rectangle<float> plot, const std::array<double, numCrossovers>& xo) const;

    struct ChannelCurves
    {
        std::array<std::vector<float>, 4> db; // L, R, M, S
        std::array<bool, 4> own {};           // a band of its own on that channel
        bool any = false;
    };

    // The summed response of every band for each channel, one value per two pixels.
    ChannelCurves computeCurves (juce::Rectangle<float> plot, const std::array<BandParams, maxBands>& bands) const;

    juce::Path pathOf (juce::Rectangle<float> plot, const std::vector<float>& db) const;

    void drawCurves (juce::Graphics& g, juce::Rectangle<float> plot, const std::array<BandParams, maxBands>& bands) const;

    void drawNodes (juce::Graphics& g, juce::Rectangle<float>, const std::array<BandParams, maxBands>& bands) const;

    // The six regions as one row of push switches along the bottom of the glass.
    void drawStrip (juce::Graphics& g, const std::array<double, numCrossovers>& xo) const;

    juce::String soloSummary() const;

    void drawSoloPill (juce::Graphics& g, juce::Rectangle<float> plot) const;

    // ---- menus ----------------------------------------------------------------------------------
    void addBandAt (BandType type, juce::Point<float> at);

    void showStripMenu();

    void showBandMenu (int band);

    void showSettingsMenu (juce::Point<float> at);

    void applyAnalyzerSettings();

    void timerCallback() override;

    static float untilt (const pdsp::SpectrumAnalyzer& a, int bin)
    {
        return a.levelDb (bin) - a.getTilt() * (float) std::log2 (std::max (a.binFrequency (bin), 1.0) / 1000.0);
    }

    // ---- reference ---------------------------------------------------------------------------------
    double usableMaxHz() const { return sampleRate * 0.45; }

    void flash (const juce::String& text)
    {
        note = text;
        noteTicks = 30 * 4;
        repaint();
    }

    void setReference (const Shape& s, const juce::String& name, bool ownStep = true);

    void loadFromState();

    // The curve and its name as the session has them, to see when UNDO or REDO changed either.
    juce::String referenceInState() const { return apvts.state.getProperty ("referenceCurve").toString() + "\n" + apvts.state.getProperty ("referenceName").toString(); }

    void loadReference();

    // The reference (dashed, levelled to this track's average) and the average itself (thin), so what MATCH compares can be seen.
    void drawReference (juce::Graphics& g, juce::Rectangle<float> plot) const;

    // Top right: what the reference is doing (learning, kept, pasted), or the message of the last action.
    void drawReferencePill (juce::Graphics& g, juce::Rectangle<float> plot) const;

    static juce::Rectangle<float> statusPillRect (juce::Rectangle<float> plot, const juce::String& text, bool atRight, float y);

    // A rounded pill with a lamp and a line of text, at the right or the left of the display.
    static void drawStatusPill (juce::Graphics& g, juce::Rectangle<float> plot, const juce::String& text, bool lit, bool atRight, float y);

    // ---- masking -----------------------------------------------------------------------------------
    static constexpr const char* maskSourceKey = "maskSource";

    // The project's choice is the truth (a host can restore it at any time): follow it, and start the averages again when it changes.
    void syncMaskSource();

    juce::Rectangle<float> maskingPillArea (const juce::String& text) const;

    void drawMaskingPill (juce::Graphics& g, juce::Rectangle<float> plot) const;

    // What to mask against: the sidechain input and every other Iris in the host, ticked when chosen. One action per item, in order.
    void addMaskSourceItems (juce::PopupMenu& menu, int& nextId, std::vector<std::function<void()>>& actions);

    void showMaskMenu();

    // Each clash zone is shaded across the display with a label at the top saying how far to cut this track there.
    juce::Rectangle<float> clashLabel (const MaskingMeter::Clash& c) const;

    void drawClashes (juce::Graphics& g, juce::Rectangle<float> plot) const;

    int clashLabelAt (juce::Point<float> at) const;

    // A bell across the zone that cuts this track far enough for the other one to sit clear of it there.
    void addClashBand (const MaskingMeter::Clash& c);

    juce::String clashTooltip (int i) const;

    // ---- resonances ------------------------------------------------------------------------------
    // A small marker on the input trace at each resonance, labelled with how far it stands out. Double-click one for a band.
    void drawResonances (juce::Graphics& g) const;

    juce::Point<float> resonancePoint (const ResonanceFinder::Resonance& r) const;

    int resonanceAt (juce::Point<float> at) const;

    // A narrow dynamic bell on the resonance: at rest it does nothing, and it cuts as far as the resonance stands out while the
    // level at that frequency is at or above what was measured (threshold 3 dB under it), so it only works while the ring is there.
    void addResonanceBand (const ResonanceFinder::Resonance& r);

    std::string resonanceTooltip (int i) const;

    static constexpr float topDb = -10.0f;

    Engine& engine;
    juce::AudioProcessorValueTreeState& apvts;
    const double& sampleRate;

    // Defaults: a 90 dB analyzer range and 4.5 dB/oct tilt, medium release; the gain axis shows +-12 dB.
    Setting spectrumRange { "Analyzer range", "spectrumRange", { { "60 dB", 60.0f }, { "90 dB", 90.0f }, { "120 dB", 120.0f } }, 1 };
    Setting speed { "Analyzer speed", "spectrumSpeed", { { "Slow", 0.8f }, { "Medium", 0.4f }, { "Fast", 0.15f } }, 1 };
    Setting tilt  { "Analyzer tilt", "spectrumTilt", { { "0 dB/oct", 0.0f }, { "3 dB/oct", 3.0f }, { "4.5 dB/oct", pdsp::SpectrumAnalyzer::defaultTilt }, { "6 dB/oct", 6.0f } }, 2 };
    Setting gainScale { "Gain scale", "gainScale", { { "+/- 6 dB", 6.0f }, { "+/- 12 dB", 12.0f }, { "+/- 18 dB", 18.0f }, { "+/- 24 dB", 24.0f } }, 1 };

    Setting markers { "Resonance markers", "resonanceMarkers", { { "Off", 0.0f }, { "On", 1.0f } }, 1 };
    Setting referenceShown { "Reference curve", "referenceShown", { { "Hidden", 0.0f }, { "Shown", 1.0f } }, 1 };

    pdsp::SpectrumAnalyzer inTrace, outTrace;
    ResonanceFinder resonances;
    std::array<float, (size_t) pdsp::SpectrumAnalyzer::numBins> untilted {};
    std::vector<ResonanceFinder::Resonance> found;
    int findTicks = 0;
    pdsp::StereoTap* sidechain = nullptr;
    const std::atomic<bool>* sidechainConnected = nullptr;
    iris::Peer* selfPeer = nullptr;
    std::unique_ptr<iris::PeerListener> listener;
    std::vector<iris::PeerInfo> others;       // the other instances, refreshed twice a second
    std::unique_ptr<pdsp::StereoTap> peerTap = std::make_unique<pdsp::StereoTap>(); // (256 KB, so on the heap) what the chosen instance sent, on its way into sideTrace
    std::array<std::array<float, 4096>, 2> peerBlock {};
    bool peerFound = false;
    pdsp::SpectrumAnalyzer sideTrace;
    std::array<float, (size_t) pdsp::SpectrumAnalyzer::numBins> sideUntilted {};
    MaskingMeter masking;
    std::vector<MaskingMeter::Clash> clashes;
    SpectrumProfile liveProfile, learnProfile;
    bool learning = false, haveReference = false;
    Shape reference {};
    std::string referenceName;
    juce::String referenceText; // referenceInState() when it was last read or written
    juce::ValueTree loadedState; // the session the settings and the reference were read from
    juce::String note;
    int noteTicks = 0;
    int selected = 0;
    juce::Point<float> hover { -1.0f, -1.0f };
};
} // namespace iris::gui
