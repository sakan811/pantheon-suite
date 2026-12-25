// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Arrange.h"
#include "../AutoWrite.h"
#include "LampButton.h"

#include <cmath>
#include <limits>
#include <map>

#include "LevelMeter.h"
#include "TrackColours.h"
#include <pantheon/ui/MeterCell.h>
#include <pantheon/ui/ValueKnob.h>

// What the Arrange*.cpp files share: the numbers of the layout, the model copied out under the lock, the waveforms and a track's header.
namespace olympus::gui
{
inline constexpr int kRulerReach = 4;    // pixels to a tempo or a time signature that a click on the ruler still means
inline constexpr int kMeterFlagTop = 23; // the ruler, from the top: tempo flags, the bars' numbers, the time signature flags

inline juce::String meterText (const MeterPoint& m)
{
    return juce::String (m.numerator) + "/" + juce::String (m.denominator);
}


// Alt (Option on the Mac) held: the change is for this track alone, not for its group.
inline bool altHeld()
{
    return juce::ModifierKeys::getCurrentModifiers().isAltDown();
}
inline constexpr int kEdgeGrab = 6;         // px at a clip's edge that trims it
inline constexpr int kFadeGrab = 7;         // px either side of a fade handle
inline constexpr int kFadeZone = 12;        // px from the top of a clip where its fade handles are
inline constexpr int kGainGrab = 6;         // px around a gain point, and either side of the gain line, that take a click
inline constexpr float kGainTopDb = 12.0f, kGainBottomDb = -60.0f; // the gain line's scale, top to bottom of a clip (the Editor clamps to it)
// The y of a gain in dB inside a clip's rectangle, and the gain of a y (clamped to the scale).
inline float gainYOf (float db, juce::Rectangle<int> r)
{
    return (float) r.getY() + (kGainTopDb - db) / (kGainTopDb - kGainBottomDb) * (float) r.getHeight();
}
inline float gainDbOfY (float y, juce::Rectangle<int> r)
{
    const float db = kGainTopDb - (y - (float) r.getY()) / (float) juce::jmax (1, r.getHeight()) * (kGainTopDb - kGainBottomDb);
    return juce::jlimit (kGainBottomDb, kGainTopDb, db);
}
inline constexpr int kClipPad = 3;          // px between a clip and the edges of its lane
inline constexpr int kMinGap = 44;          // px between two grid lines the ruler will draw
inline constexpr double kMinZoom = 0.05, kMaxZoom = 4000.0;
inline constexpr double kFallbackRate = 48000.0;

inline bool isAudioFile (const juce::File& f) { return f.hasFileExtension ("wav;aif;aiff;flac;mp3;m4a;ogg;caf"); }
inline bool isMidiFile (const juce::File& f) { return f.hasFileExtension ("mid;midi"); }
inline bool isImportFile (const juce::File& f) { return isAudioFile (f) || isMidiFile (f); }

inline juce::String panText (double v)
{
    if (std::abs (v) < 0.005) return "C";
    return (v < 0 ? "L" : "R") + juce::String (juce::roundToInt (std::abs (v) * 100.0));
}

inline juce::String trackFaderTooltip (double db)
{
    const juce::String value = db <= -100.0 ? juce::String ("-inf") : (db >= 0.0 ? "+" : "") + juce::String (db, 1);
    return "Fader " + value + " dB (drag, double-click for 0 dB)";
}

// "L30", "R30", "C" or a plain number from -1 to 1; NaN for anything else.
inline double panFromText (const juce::String& text)
{
    const auto t = text.trim().toUpperCase();
    if (t == "C" || t == "CENTRE" || t == "CENTER") return 0.0;
    if (t.startsWithChar ('L') || t.startsWithChar ('R'))
    {
        const auto digits = t.substring (1).trim();
        if (! digits.containsOnly ("0123456789.")) return std::numeric_limits<double>::quiet_NaN();
        const double p = juce::jlimit (0.0, 1.0, digits.getDoubleValue() / 100.0);
        return t.startsWithChar ('L') ? -p : p;
    }
    if (! t.containsOnly ("0123456789.-+")) return std::numeric_limits<double>::quiet_NaN();
    return juce::jlimit (-1.0, 1.0, t.getDoubleValue());
}

// The grid step in beats for the zoom: the smallest of the usual steps (and whole bars) that leaves at least kMinGap pixels between lines.
inline double chooseStepBeats (const TempoMap& tempo, double pxPerBeat)
{
    const double bpb = tempo.beatsPerBarAt (0.0);   // the step is chosen once, from the first metre
    double best = -1.0, largest = 0.0;
    auto consider = [&] (double c)
    {
        largest = std::max (largest, c);
        if (c * pxPerBeat >= kMinGap && (best < 0.0 || c < best)) best = c;
    };
    double c = 0.125;
    for (int k = 0; k <= 12; ++k, c *= 2.0) consider (c);
    c = bpb;
    for (int k = 0; k <= 8; ++k, c *= 2.0) consider (c);
    return best > 0.0 ? best : largest;
}

// A push switch with its lamp in the colour it is given (the kit's look-and-feel lights every switch in one colour).
class ArrangeLamp : public juce::TextButton
{
public:
    using juce::TextButton::TextButton;
    juce::Colour lamp = colours::highlight;
    void paintButton (juce::Graphics& g, bool highlighted, bool down) override
    {
        ui::hw::drawPushButton (g, getLocalBounds().toFloat(), getToggleState(), lamp, down, highlighted, isEnabled());
        g.setFont (ui::labelFont (juce::jmin (10.0f, (float) getHeight() * 0.5f)));
        g.setColour (getToggleState() ? colours::lampInk : colours::text);
        g.drawText (getButtonText().toUpperCase(), getLocalBounds().translated (0, down ? 1 : 0), juce::Justification::centred);
    }
};

// ---- the model, copied out under the lock --------------------------------------------------------------------------------------
struct ArrangeSnapshot
{
    struct TrackView
    {
        struct PluginParamInfo { int slot = 0; int param = 0; juce::String name; };
        juce::String name;
        juce::uint32 colour = 0;   // ARGB, 0 = automatic
        int group = -1;
        bool polarity = false;
        bool soloIsolate = false, soloSafe = false, mutePreSends = true, frozen = false;
        float width = 1.0f;
        juce::StringArray playlists;     // their names (one for a track with none of its own)
        int activePlaylist = 0;
        juce::StringArray chain;         // the plugins of the track, in order
        float gainDb = 0.0f, pan = 0.0f;
        bool mute = false, solo = false;
        bool armed = false;
        MonitorMode monitor = MonitorMode::Off;
        int inputLeft = 0, inputRight = -1;
        float peakL = 0.0f, peakR = 0.0f; // only when taken with peaks: the maximum since the last read
        bool isMidi = false;
        bool hasInstrument = false;
        bool instrumentBypassed = false;
        juce::String instrumentName;
        TrackKind kind = TrackKind::Audio;
        int outputTrack = -1;
        std::vector<AuxSend> sends;
        std::vector<Clip> clips;
        std::vector<MidiClip> midiClips;
        bool showAutomation = false;
        bool showTakes = false;
        juce::String activeAutoTarget { "volume" };
        std::vector<AutomationLane> automation;
        std::vector<PluginParamInfo> pluginParams;
    };

    double rate = kFallbackRate;
    TempoMap tempo;
    std::vector<TrackGroup> groups;
    Grid grid = Grid::Quarter;
    bool snapOn = true;
    bool loopOn = false;
    juce::int64 loopStart = 0, loopEnd = 0;
    bool punchOn = false;                  // the punch lane (F5): its range, drawn dim while it is off
    juce::int64 punchStart = 0, punchEnd = 0;
    std::vector<Marker> markers;
    std::vector<TrackView> tracks;
    juce::int64 length = 0;
    bool layered = false;        // the session's layered flag, and its crossfade in ms and samples
    int crossfadeMs = 10;
    int crossfadeSamples = 0;
};

inline bool sameArrangeVisual (const ArrangeSnapshot& a, const ArrangeSnapshot& b)
{
    if (! juce::exactlyEqual (a.rate, b.rate) || a.grid != b.grid || a.loopOn != b.loopOn || a.loopStart != b.loopStart || a.loopEnd != b.loopEnd
        || a.punchOn != b.punchOn || a.punchStart != b.punchStart || a.punchEnd != b.punchEnd)
        return false;
    if (a.layered != b.layered || a.crossfadeSamples != b.crossfadeSamples)
        return false;
    if (a.tempo.points.size() != b.tempo.points.size() || a.tempo.meters.size() != b.tempo.meters.size()
        || ! std::equal (a.tempo.meters.begin(), a.tempo.meters.end(), b.tempo.meters.begin(),
                         [] (const MeterPoint& x, const MeterPoint& y) { return x.bar == y.bar && x.numerator == y.numerator && x.denominator == y.denominator; }))
        return false;
    for (size_t i = 0; i < a.tempo.points.size(); ++i)
        if (! juce::exactlyEqual (a.tempo.points[i].beat, b.tempo.points[i].beat) || ! juce::exactlyEqual (a.tempo.points[i].bpm, b.tempo.points[i].bpm)
            || a.tempo.points[i].ramp != b.tempo.points[i].ramp)
            return false;
    if (a.markers.size() != b.markers.size())
        return false;
    for (size_t i = 0; i < a.markers.size(); ++i)
        if (a.markers[i].start != b.markers[i].start || a.markers[i].name != b.markers[i].name)
            return false;
    if (a.tracks.size() != b.tracks.size())
        return false;
    for (size_t i = 0; i < a.tracks.size(); ++i)
    {
        const auto& ta = a.tracks[i];
        const auto& tb = b.tracks[i];
        if (ta.name != tb.name || ta.mute != tb.mute || ta.isMidi != tb.isMidi
            || ta.hasInstrument != tb.hasInstrument || ta.instrumentBypassed != tb.instrumentBypassed || ta.instrumentName != tb.instrumentName
            || ta.kind != tb.kind || ta.outputTrack != tb.outputTrack
            || ta.sends.size() != tb.sends.size() || ta.showAutomation != tb.showAutomation || ta.activeAutoTarget != tb.activeAutoTarget
            || ta.showTakes != tb.showTakes
            || ta.clips.size() != tb.clips.size() || ta.midiClips.size() != tb.midiClips.size() || ta.automation.size() != tb.automation.size())
            return false;
        for (size_t si = 0; si < ta.sends.size(); ++si)
        {
            const auto& sa = ta.sends[si];
            const auto& sb = tb.sends[si];
            if (sa.targetTrack != sb.targetTrack || ! juce::exactlyEqual (sa.levelDb, sb.levelDb)
                || sa.preFader != sb.preFader || sa.mute != sb.mute)
                return false;
        }
        for (size_t mc = 0; mc < ta.midiClips.size(); ++mc)
        {
            const auto& ma = ta.midiClips[mc];
            const auto& mb = tb.midiClips[mc];
            if (ma.start != mb.start || ma.length != mb.length || ma.mute != mb.mute || ma.name != mb.name
                || ma.notes.size() != mb.notes.size())
                return false;
            for (size_t ni = 0; ni < ma.notes.size(); ++ni)
            {
                const auto& na = ma.notes[ni];
                const auto& nb = mb.notes[ni];
                if (! juce::exactlyEqual (na.startBeat, nb.startBeat) || ! juce::exactlyEqual (na.durationBeats, nb.durationBeats)
                    || na.pitch != nb.pitch || na.velocity != nb.velocity || na.channel != nb.channel)
                    return false;
            }
        }
        for (size_t l = 0; l < ta.automation.size(); ++l)
        {
            const auto& la = ta.automation[l];
            const auto& lb = tb.automation[l];
            if (la.targetId != lb.targetId || la.enabled != lb.enabled || la.points.size() != lb.points.size())
                return false;
            for (size_t p = 0; p < la.points.size(); ++p)
                if (la.points[p].sample != lb.points[p].sample
                    || ! juce::exactlyEqual (la.points[p].value, lb.points[p].value)
                    || la.points[p].curve != lb.points[p].curve)
                    return false;
        }
        for (size_t c = 0; c < ta.clips.size(); ++c)
        {
            const auto& ca = ta.clips[c];
            const auto& cb = tb.clips[c];
            if (ca.start != cb.start || ca.offset != cb.offset || ca.length != cb.length
                || ! juce::exactlyEqual (ca.gainDb, cb.gainDb) || ca.fadeIn != cb.fadeIn || ca.fadeOut != cb.fadeOut
                || ca.mute != cb.mute || ca.name != cb.name || ca.audio.get() != cb.audio.get() || ca.layer != cb.layer
                || ca.takeGroup != cb.takeGroup || ca.takeIndex != cb.takeIndex || ca.comp != cb.comp
                || ! std::equal (ca.gainEnv.begin(), ca.gainEnv.end(), cb.gainEnv.begin(), cb.gainEnv.end(),
                                 [] (const ClipGainPoint& x, const ClipGainPoint& y) { return x.at == y.at && juce::exactlyEqual (x.db, y.db); }))
                return false;
        }
    }
    return true;
}

// The peaks of an audio file: per block of 256 frames, the lowest and the highest sample of either channel. Built once per file.
struct ArrangeWaves
{
    static constexpr int kBlock = 256;

    struct Peaks
    {
        std::weak_ptr<const juce::AudioBuffer<float>> owner;
        std::vector<float> lo, hi;
    };
    std::map<const juce::AudioBuffer<float>*, Peaks> peaks;

    const Peaks& of (const std::shared_ptr<const juce::AudioBuffer<float>>& audio)
    {
        for (auto it = peaks.begin(); it != peaks.end();)
            it = it->second.owner.expired() ? peaks.erase (it) : std::next (it);

        auto& entry = peaks[audio.get()];
        if (entry.owner.expired())
        {
            entry.owner = audio;
            const int frames = audio->getNumSamples(), channels = audio->getNumChannels();
            const int blocks = (frames + kBlock - 1) / kBlock;
            entry.lo.assign ((size_t) blocks, 0.0f);
            entry.hi.assign ((size_t) blocks, 0.0f);
            for (int b = 0; b < blocks; ++b)
            {
                const int start = b * kBlock, n = juce::jmin (kBlock, frames - start);
                float lo = 1.0f, hi = -1.0f;
                for (int ch = 0; ch < channels; ++ch)
                {
                    const float* p = audio->getReadPointer (ch) + start;
                    for (int i = 0; i < n; ++i) { lo = std::min (lo, p[i]); hi = std::max (hi, p[i]); }
                }
                entry.lo[(size_t) b] = lo;
                entry.hi[(size_t) b] = hi;
            }
        }
        return entry;
    }
};

// ---- one track's header: name, M, S, FX, X, pan, R, IN, fader and meter -------------------------------------------------------------
class ArrangeTrackHeader : public juce::Component
{
public:
    ArrangeTrackHeader (ArrangeView& owner, int position)
        : view (owner), index (position), panKnob (ui::ValueKnob::Layout::beside)
    {
        nameLabel.setFont (ui::font (12.5f, juce::Font::bold));
        nameLabel.setColour (juce::Label::textColourId, colours::text);
        nameLabel.setEditable (false, true);
        nameLabel.setTooltip ("Double-click to rename the track, drag it up or down to move the track, right-click for its menu");
        nameLabel.onEditorShow = [this] { editingName = true; };
        nameLabel.onEditorHide = [this] { editingName = false; };
        nameLabel.addMouseListener (this, false);   // its right-click is the track menu (mouseDown)
        nameLabel.onTextChange = [this]
        {
            if (refused()) return;
            juce::String error;
            if (! view.editor.renameTrack (index, nameLabel.getText(), error)) view.report (error);
            view.edited();
        };
        addAndMakeVisible (nameLabel);

        muteButton.setClickingTogglesState (true);
        muteButton.lamp = colours::bad;
        // a header switch never takes the keyboard: Space and the other transport keys reach the window
        for (auto* b : std::initializer_list<juce::Component*> { &muteButton, &soloButton, &autoButton, &autoTargetButton, &autoModeButton, &autoEnableButton, &fxButton, &removeButton, &armButton, &inputButton, &monitorButton, &instButton }) b->setWantsKeyboardFocus (false);
        faderSlider.setWantsKeyboardFocus (false);
        panKnob.setWantsKeyboardFocus (false);
        autoButton.setClickingTogglesState (true);
        autoButton.lamp = colours::accent;
        autoButton.setTooltip ("Show or hide the automation lane");
        autoButton.onClick = [this]
        {
            if (refused()) return;
            juce::String error;
            if (! view.editor.setTrackShowAutomation (index, autoButton.getToggleState(), error)) view.report (error);
            view.edited();
        };
        autoTargetButton.setTooltip ("Choose the parameter to automate");
        autoTargetButton.onClick = [this] { view.autoTargetMenu (index); };
        autoModeButton.setWantsKeyboardFocus (false);
        autoModeButton.lamp = colours::bad;   // lit (red) while the lane writes
        autoModeButton.setTooltip ("The lane's automation mode. READ plays it. TOUCH records while the control is held. LATCH records from the first touch "
                                   "until playback stops and holds the last value. WRITE records from the start of playback until it stops, then the lane "
                                   "becomes TOUCH. Click to go to the next mode.");
        autoModeButton.onClick = [this]
        {
            if (refused()) return;
            const auto snap = view.snapshot();
            if (! juce::isPositiveAndBelow (index, (int) snap.tracks.size())) return;
            const auto& t = snap.tracks[(size_t) index];
            AutoMode current = AutoMode::Read;
            for (const auto& lane : t.automation)
                if (lane.targetId == t.activeAutoTarget) { current = lane.mode; break; }
            const auto next = (AutoMode) (((int) current + 1) % 4);   // READ -> TOUCH -> LATCH -> WRITE -> READ
            juce::String error;
            if (! view.editor.setAutomationMode (index, t.activeAutoTarget, next, error)) view.report (error);
            view.edited();
        };
        autoEnableButton.setClickingTogglesState (true);
        autoEnableButton.lamp = colours::good;
        autoEnableButton.setTooltip ("Enable or bypass this automation lane");
        autoEnableButton.onClick = [this]
        {
            if (refused()) return;
            const auto snap = view.snapshot();
            if (juce::isPositiveAndBelow (index, (int) snap.tracks.size()))
            {
                juce::String error;
                if (! view.editor.setAutomationLaneEnabled (index, snap.tracks[(size_t) index].activeAutoTarget,
                                                            autoEnableButton.getToggleState(), error))
                    view.report (error);
                view.edited();
            }
        };
        muteButton.setTooltip ("Mute the track");
        muteButton.onClick = [this]
        {
            if (refused()) return;
            juce::String error;
            if (! view.editor.setTrackMute (index, muteButton.getToggleState(), error, altHeld())) view.report (error);
            view.edited();
        };
        soloButton.setClickingTogglesState (true);
        soloButton.lamp = colours::good;
        soloButton.setTooltip ("Solo the track");
        soloButton.onClick = [this]
        {
            if (refused()) return;
            juce::String error;
            if (! view.editor.setTrackSolo (index, soloButton.getToggleState(), error, altHeld()))
            {
                soloButton.setToggleState (! soloButton.getToggleState(), juce::dontSendNotification); // a refused solo must not look set
                view.report (error);
            }
            view.edited();
        };
        fxButton.lamp = colours::highlight;
        fxButton.setTooltip ("The plugins of this track");
        fxButton.onClick = [this] { if (view.onTrackMenu) view.onTrackMenu (index); };
        removeButton.lamp = colours::bad;
        removeButton.setTooltip ("Remove the track");
        removeButton.onClick = [this] { if (view.onRemoveTrack) view.onRemoveTrack (index); };
        armButton.setClickingTogglesState (true);
        armButton.lamp = colours::bad;
        armButton.setTooltip ("Arm the track to record it (REC). Its input is beside it; the meter shows that input while the transport is stopped.");
        armButton.onClick = [this]
        {
            if (refused()) return;
            juce::String error;
            if (! view.session.setTrackArm (index, armButton.getToggleState(), error, altHeld())) view.report (error);
            view.edited();
        };
        inputButton.setTooltip ("The device input this track records. Click to choose it.");
        inputButton.onClick = [this] { if (view.onInputMenu) view.onInputMenu (index); };
        // MON cycles OFF, AUTO, IN, OFF; its lamp is pink on AUTO and green on IN (the lamps of the kit's colours)
        monitorButton.setTooltip ("Input monitoring: OFF, AUTO (hear the input while stopped or recording) or IN (always). "
                                  "The input is heard after the track's plugins and their latency; use headphones, speakers feed back.");
        monitorButton.onClick = [this]
        {
            if (refused()) return;
            const MonitorMode next = monitorMode == MonitorMode::Off ? MonitorMode::Auto
                                   : (monitorMode == MonitorMode::Auto ? MonitorMode::In : MonitorMode::Off);
            juce::String error;
            if (! view.editor.setTrackMonitor (index, next, error)) view.report (error);
            view.edited();
        };
        instButton.lamp = colours::accent;
        instButton.setClickingTogglesState (false);
        instButton.onClick = [this] { if (view.onInstrumentMenu) view.onInstrumentMenu (index); };
        for (auto* b : std::initializer_list<juce::Component*> { &muteButton, &soloButton, &autoButton, &fxButton, &removeButton, &armButton, &inputButton, &monitorButton }) addAndMakeVisible (*b);
        addChildComponent (instButton);
        addChildComponent (autoTargetButton);
        takesButton.setClickingTogglesState (true);
        takesButton.lamp = colours::highlight;
        takesButton.setWantsKeyboardFocus (false);
        takesButton.setTooltip ("Show each take of this track under it: drag across a take's lane to comp a range from it, click its label to put it on top.");
        takesButton.onClick = [this]
        {
            if (refused()) return;
            juce::String error;
            if (! view.editor.setTrackShowTakes (index, takesButton.getToggleState(), error)) view.report (error);
            view.edited();
        };
        addChildComponent (takesButton);
        addChildComponent (autoModeButton);
        addChildComponent (autoEnableButton);

        panKnob.setup ("Pan", -1.0, 1.0, 0.0, 0.0, [] (double v) { return panText (v); }, [] (const juce::String& t) { return panFromText (t); },
                       "Balance: drag, or click the number and type L30, C or R30.");
        panKnob.onGestureStart = [this]
        {
            if (pressRefused = refused(); pressRefused) return;
            panGesture = std::make_unique<Gesture> (view.editor, "Track pan");
            if (view.automation != nullptr) view.automation->begin (index, "pan");
        };
        panKnob.onGestureEnd = [this]
        {
            if (std::exchange (pressRefused, false)) { keepMix(); return; }
            if (view.automation != nullptr) view.automation->end (index, "pan");
            panGesture.reset();
        };
        panKnob.onChange = [this] (double v)
        {
            if (pressRefused || view.session.renderRunning()) { keepMix(); return; }
            juce::String error;
            if (! view.editor.setTrackPan (index, (float) v, error)) view.report (error);
            view.changed();
        };
        addAndMakeVisible (panKnob);

        faderSlider.setSliderStyle (juce::Slider::LinearHorizontal);
        faderSlider.setTextBoxStyle (juce::Slider::NoTextBox, true, 0, 0);
        faderSlider.setLookAndFeel (&view.look);
        faderSlider.setRange (-100.0, 12.0, 0.01);
        faderSlider.setDoubleClickReturnValue (true, 0.0);
        faderSlider.setTooltip (trackFaderTooltip (0.0));
        faderSlider.onDragStart = [this]
        {
            if (pressRefused = refused(); pressRefused) return;
            gainGesture = std::make_unique<Gesture> (view.editor, "Track gain");
            if (view.automation != nullptr) view.automation->begin (index, "volume");
        };
        faderSlider.onDragEnd = [this]
        {
            if (std::exchange (pressRefused, false)) { keepMix(); return; }
            if (view.automation != nullptr) view.automation->end (index, "volume");
            gainGesture.reset();
        };
        faderSlider.onValueChange = [this]
        {
            if (pressRefused || view.session.renderRunning()) { keepMix(); return; }
            juce::String error;
            if (! view.editor.setTrackGain (index, (float) faderSlider.getValue(), error, altHeld())) view.report (error);
            lastTooltipGain = (float) faderSlider.getValue();
            faderSlider.setTooltip (trackFaderTooltip (faderSlider.getValue()));
            view.changed();
        };
        addAndMakeVisible (faderSlider);
    }

    // An edit while a render runs is refused, and the control goes back to what the track has.
    bool refused()
    {
        if (! view.refusedByRender()) return false;
        view.syncHeaders (false);
        return true;
    }
    bool pressRefused = false;   // to the end of its drag, also when the render ends meanwhile
    // The same for a value that a drag goes on sending: the press has said why.
    void keepMix()
    {
        const auto s = view.snapshotPtr();
        if (! juce::isPositiveAndBelow (index, (int) s->tracks.size())) return;
        faderSlider.setValue (s->tracks[(size_t) index].gainDb, juce::dontSendNotification);
        panKnob.setValue (s->tracks[(size_t) index].pan);
    }

    // the name's right-click opens the track menu; a click on a switch or fader with Alt (Option) acts on this track alone, not its group
    void mouseDown (const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
        {
            if (e.eventComponent == &nameLabel)
                view.trackNameMenu (index);
            return;
        }
        view.headerPressed (index, e.getEventRelativeTo (&view).getPosition());   // the name or the header's empty area: the start of a drag
    }

    void mouseDrag (const juce::MouseEvent& e) override
    {
        beginDragAutoRepeat (40);   // a pointer held past the lanes' edge goes on scrolling them
        view.headerDragged (e.getEventRelativeTo (&view).getPosition());
    }

    void mouseUp (const juce::MouseEvent&) override { view.headerReleased(); }

    // the header's colour, painted as a strip down its left edge
    void setStripColour (juce::Colour c)
    {
        if (stripColour == c) return;
        stripColour = c;
        repaint();
    }

    ~ArrangeTrackHeader() override
    {
        faderSlider.setLookAndFeel (nullptr);
    }

    juce::Colour stripColour { colours::panelEdge };

    void setState (const juce::String& title, float gainDb, float panValue, bool isMuted, bool isSoloed, bool isArmed, const juce::String& input,
                   bool showAuto, const juce::String& targetLabel, bool autoLaneEnabled, bool busTrack,
                   bool midiTrack, bool hasInstrument, bool instrumentBypassed, const juce::String& instrumentName)
    {
        if (isBus != busTrack)
        {
            isBus = busTrack;
            repaint();
        }
        if (! editingName && nameLabel.getText() != title)
            nameLabel.setText (title, juce::dontSendNotification);
        if (! faderSlider.isMouseButtonDown())
        {
            if (std::abs (faderSlider.getValue() - (double) gainDb) > 1e-4)
                faderSlider.setValue (gainDb, juce::dontSendNotification);
            if (! juce::exactlyEqual (lastTooltipGain, gainDb))
            {
                lastTooltipGain = gainDb;
                const auto tip = trackFaderTooltip (gainDb);
                if (faderSlider.getTooltip() != tip)
                    faderSlider.setTooltip (tip);
            }
        }
        if (panGesture == nullptr && std::abs (panKnob.getValue() - (double) panValue) > 1e-4)
            panKnob.setValue (panValue);
        muteButton.setToggleState (isMuted, juce::dontSendNotification);
        soloButton.setToggleState (isSoloed, juce::dontSendNotification);
        armButton.setToggleState (isArmed, juce::dontSendNotification);
        armButton.setEnabled (! isBus);
        armButton.setVisible (! isBus);
        const bool showInput = ! isBus && ! midiTrack;
        const bool showInst = ! isBus && midiTrack;
        inputButton.setEnabled (showInput);
        inputButton.setVisible (showInput);
        instButton.setEnabled (showInst);
        instButton.setVisible (showInst);
        if (isBus)
        {
            const juce::String busTip ("Bus track receives routed tracks/sends");
            if (armButton.getTooltip() != busTip) armButton.setTooltip (busTip);
            if (inputButton.getTooltip() != busTip) inputButton.setTooltip (busTip);
        }
        else
        {
            const juce::String armTip ("Arm the track to record it (REC). Its input is beside it; the meter shows that input while the transport is stopped.");
            const juce::String inTip ("The device input this track records. Click to choose it.");
            if (armButton.getTooltip() != armTip) armButton.setTooltip (armTip);
            if (inputButton.getTooltip() != inTip) inputButton.setTooltip (inTip);
        }
        if (showInst)
        {
            instButton.setToggleState (hasInstrument && ! instrumentBypassed, juce::dontSendNotification);
            const juce::String instTip = hasInstrument
                ? ("Instrument: " + instrumentName + (instrumentBypassed ? " (bypassed)" : ""))
                : juce::String ("Instrument: Built-in BasicSynth (click to choose)");
            if (instButton.getTooltip() != instTip)
                instButton.setTooltip (instTip);
        }
        else
        {
            instButton.setToggleState (false, juce::dontSendNotification);
        }
        if (inputButton.getButtonText() != input) inputButton.setButtonText (input);
        autoButton.setToggleState (showAuto, juce::dontSendNotification);
        if (autoTargetButton.isVisible() != showAuto) autoTargetButton.setVisible (showAuto);
        if (autoEnableButton.isVisible() != showAuto) autoEnableButton.setVisible (showAuto);
        if (autoModeButton.isVisible() != showAuto) autoModeButton.setVisible (showAuto);
        if (autoTargetButton.getButtonText() != targetLabel) autoTargetButton.setButtonText (targetLabel);
        autoEnableButton.setToggleState (autoLaneEnabled, juce::dontSendNotification);
    }

    // The lane's mode button: its text is the mode, its lamp is lit while the lane writes.
    // The MON button: lit pink on AUTO, green on IN, unlit on OFF; enabled for an audio track only (a bus has no MON, a MIDI track no input).
    void setMonitor (MonitorMode mode, bool audioTrack)
    {
        monitorMode = mode;
        monitorButton.setToggleState (mode != MonitorMode::Off, juce::dontSendNotification);
        monitorButton.lamp = mode == MonitorMode::In ? colours::good : colours::highlight;
        monitorButton.setEnabled (audioTrack);
        monitorButton.setVisible (! isBus);
    }

    void setAutoMode (AutoMode mode, bool writing)
    {
        const juce::String text = juce::String (autoModeName (mode)).toUpperCase();
        if (autoModeButton.getButtonText() != text) autoModeButton.setButtonText (text);
        autoModeButton.setToggleState (writing, juce::dontSendNotification);
    }

    // The meter: the level falls back by a few dB between reads, the held mark more slowly (MeterBallistics, shared with the master).
    void addPeaks (float peakL, float peakR)
    {
        const float prevLevel = meter.level, prevHold = meter.hold;
        meter.add ((float) dbOf (std::max (peakL, peakR)));
        if (std::abs (meter.level - prevLevel) > 1e-4f || std::abs (meter.hold - prevHold) > 1e-4f)
            repaint();
    }

    void resized() override
    {
        const int w = getWidth();
        nameLabel.setBounds (8, 5, w - (takesButton.isVisible() ? 160 : 114), 20);
        takesButton.setBounds (w - 150, 5, 42, 20);
        autoButton.setBounds (w - 102, 5, 36, 20);
        fxButton.setBounds (w - 62, 5, 32, 20);
        removeButton.setBounds (w - 26, 5, 20, 20);
        muteButton.setBounds (8, 30, 26, 22);
        soloButton.setBounds (38, 30, 26, 22);
        panKnob.setBounds (66, 27, 100, 32);
        armButton.setBounds (8, 62, 26, 22);
        inputButton.setBounds (38, 62, 58, 22);
        monitorButton.setBounds (100, 62, 36, 22);
        instButton.setBounds (38, 62, 58, 22);
        faderSlider.setBounds (142, 66, w - 150, 16);
        if (getHeight() > ArrangeView::kLaneHeight)
        {
            const int autoY = ArrangeView::kLaneHeight + takeHeight + 12;
            autoTargetButton.setBounds (8, autoY, w - 104, 24);
            autoModeButton.setBounds (w - 92, autoY, 42, 24);
            autoEnableButton.setBounds (w - 46, autoY, 38, 24);
        }
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        const auto base = isBus ? colours::panel.interpolatedWith (colours::accent, 0.08f) : colours::panel;
        ui::hw::fillMetal (g, area, base);
        g.setColour (stripColour);
        g.fillRect (0.0f, 0.0f, 4.0f, area.getHeight());
        g.setColour (colours::brown.withAlpha (0.6f));
        g.fillRect (area.removeFromBottom (1.0f));
        if (isBus)
        {
            const juce::Rectangle<float> badge (8.0f, 64.0f, 52.0f, 18.0f);
            g.setColour (colours::accent.withAlpha (0.16f));
            g.fillRoundedRectangle (badge, 3.0f);
            g.setColour (colours::accent.withAlpha (0.65f));
            g.drawRoundedRectangle (badge, 3.0f, 1.0f);
            g.setFont (ui::labelFont (9.5f));
            g.setColour (colours::accent);
            g.drawText ("[BUS]", badge, juce::Justification::centred, false);
        }
        if (getHeight() > ArrangeView::kLaneHeight)
        {
            g.setColour (colours::panelEdge);
            g.fillRect (0, ArrangeView::kLaneHeight, getWidth(), 1);
        }

        ui::MeterCell cell;
        cell.area = juce::Rectangle<float> (172.0f, 17.0f, 80.0f, ui::MeterCell::kTitleHeight + ui::MeterCell::kWindowHeight);
        paintLevelBar (g, cell.drawTrack (g), meter);
    }

    ArrangeView& view;
    int index;
    ArrangeLamp armButton { "R" };
    juce::TextButton inputButton { "IN" };
    LampButton monitorButton { "MON" };
    ArrangeLamp instButton { "INST" };
    ArrangeLamp autoButton { "AUTO" };
    juce::TextButton autoTargetButton { "VOL" };
    LampButton autoModeButton { "READ" };
    ArrangeLamp takesButton { "TAKES" };   // shown for a track with a take group of two or more takes, and while the lanes are open (F8)
    juce::Slider& fader() { return faderSlider; }
    juce::Button& solo() { return soloButton; }
    juce::Component& nameComponent() { return nameLabel; }
    // The TAKES switch and the take sub-lanes under the main lane: `laneHeight` is their height in pixels, which moves the automation controls.
    void setTakes (bool available, bool on, int laneHeight)
    {
        const bool layoutChanged = takesButton.isVisible() != available || takeHeight != laneHeight;
        takesButton.setVisible (available);
        takesButton.setToggleState (on, juce::dontSendNotification);
        takeHeight = laneHeight;
        if (layoutChanged)
            resized();
    }
    bool isInteracting() const { return editingName || faderSlider.isMouseButtonDown() || panGesture != nullptr || gainGesture != nullptr; }

private:
    bool editingName = false;
    bool isBus = false;
    int takeHeight = 0;                 // the take sub-lanes' height under the main lane (setTakes)
    MonitorMode monitorMode = MonitorMode::Off;
    float lastTooltipGain = std::numeric_limits<float>::quiet_NaN();
    MeterBallistics meter;
    juce::Label nameLabel;
    ArrangeLamp muteButton { "M" }, soloButton { "S" }, fxButton { "FX" }, removeButton { "X" }, autoEnableButton { "ON" };
    ui::ValueKnob panKnob;
    juce::Slider faderSlider;
    std::unique_ptr<Gesture> panGesture, gainGesture;
};


// Editor::snap with the snapshot's grid: it takes no lock, so a seek works while a render runs.
static juce::int64 snapped (const ArrangeSnapshot& s, juce::int64 sample)
{
    const auto at = juce::jmax ((juce::int64) 0, sample);
    return s.snapOn ? juce::jmax ((juce::int64) 0, (juce::int64) std::llround (s.tempo.snapSample ((double) at, s.grid))) : at;
}

// A track offers TAKES when one of its take groups has at least two takes (clips that are not comps).
inline bool hasTakeGroupWith2Clips (const ArrangeSnapshot::TrackView& t)
{
    for (const auto& a : t.clips)
    {
        if (a.takeGroup < 0 || a.comp) continue;
        int n = 0;
        for (const auto& b : t.clips)
            if (b.takeGroup == a.takeGroup && ! b.comp && ++n >= 2) return true;
    }
    return false;
}
} // namespace olympus::gui
