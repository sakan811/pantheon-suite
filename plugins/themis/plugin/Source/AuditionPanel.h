// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "PluginProcessor.h"
#include "ThemisUi.h"

#include <array>

// Solo / Mute for the stereo image, the channels and the six main bands of music (shared with the other plugins): the only controls that change what you hear.
// With nothing pressed the audio passes through untouched. State lives in the processor (not saved with the session);
// this panel only mirrors it, so the master plan's "hear it" rows and the buttons stay in step.
class AuditionPanel : public juce::Component
{
public:
    explicit AuditionPanel (ThemisProcessor& p) : proc (p)
    {
        for (int i = 0; i < themis::kNumSources; ++i)
        {
            const auto source = static_cast<themis::Source> (i);
            setup (solo[static_cast<size_t> (i)], "S", colours::warn, "Solo " + juce::String (themis::sourceName (source)) + ": hear only " + describe (source),
                   [this, source] { toggle (source, true); });
            setup (mute[static_cast<size_t> (i)], "M", colours::bad, "Mute " + juce::String (themis::sourceName (source)) + ": hear everything except " + describe (source),
                   [this, source] { toggle (source, false); });
        }
        clear.setButtonText ("CLEAR");
        clear.setTooltip ("Release every Solo and Mute: the output is the input again, bit for bit.");
        clear.onClick = [this] { proc.setAudition ({}); proc.setStreamingPreview (false); proc.setReferenceOn (false); update(); };
        addAndMakeVisible (clear);

        setup (preview, "ON", colours::warn, "Streaming preview: hear the master turned down the way a normalising service plays it (to the Deliver for "
                                             "target; a quieter master is left alone). Louder-than-target masters lose their level advantage here, so "
                                             "you hear what the limiting cost", [this] { proc.setStreamingPreview (!proc.streamingPreview()); update(); });
        setup (load, "LOAD", colours::warn, "Load a reference track (wav / aiff / flac / ogg; mp3 / m4a where the system decodes them; the first "
                                            "6 minutes). It is measured once and played at the loudness the master is heard at. With one loaded, a menu: another track, or remove it", [this] { loadClicked(); });
        setup (ab, "REF", colours::warn, "Switch between the master and the reference, loudness-matched, at the same place on the host's timeline", 
               [this] { proc.setReferenceOn (!proc.referenceOn()); update(); });
        refTip = ab.getTooltip();
        update();
    }

    // Mirrors the processor's switches (message thread, ~30 Hz).
    void update()
    {
        const auto sw = proc.auditionSwitches();
        const bool wasActive = active;
        active = sw.active();
        for (int i = 0; i < themis::kNumSources; ++i)
        {
            const auto b = themis::Switches::bit (static_cast<themis::Source> (i));
            solo[static_cast<size_t> (i)].setToggleState ((sw.solo & b) != 0, juce::dontSendNotification);
            mute[static_cast<size_t> (i)].setToggleState ((sw.mute & b) != 0, juce::dontSendNotification);
        }
        preview.setToggleState (proc.streamingPreview(), juce::dontSendNotification);
        ab.setToggleState (proc.referenceOn(), juce::dontSendNotification);
        ab.setEnabled (proc.hasReference() && proc.whyReferenceIsOff().isEmpty());
        if (const auto why = proc.whyReferenceIsOff(); why != shownProblem)
        {
            shownProblem = why;
            ab.setTooltip (why.isEmpty() ? refTip : "The reference is off since the sample rate changed: " + why.trimCharactersAtEnd (".") + ". LOAD it again.");
        }
        active = active || proc.streamingPreview() || proc.referenceOn();
        clear.setEnabled (active);
        const auto text = compareText();
        if (text != shownCompare)
        {
            shownCompare = text;
            repaint();
        }
        if (wasActive != active)
            repaint();
    }

    void paint (juce::Graphics& g) override
    {
        auto area = getLocalBounds().toFloat();
        ui::hw::drawModule (g, area);
        if (active)
        {
            g.setColour (colours::bad.withAlpha (0.20f));
            g.drawRoundedRectangle (area.reduced (0.5f), 6.0f, 4.0f);
            g.setColour (colours::bad.withAlpha (0.85f));
            g.drawRoundedRectangle (area.reduced (0.5f), 6.0f, 1.5f);
        }

        ui::hw::drawLabel (g, "AUDITION", titleBounds, juce::Justification::centredLeft);
        if (active)
        {
            ui::hw::drawLamp (g, { static_cast<float> (alertBounds.getX()) + 3.0f, static_cast<float> (alertBounds.getCentreY()) }, 3.0f, colours::bad);
            const auto textArea = alertBounds.withTrimmedLeft (11);
            const bool fits = juce::GlyphArrangement::getStringWidth (ui::labelFont (9.0f), "OUTPUT ALTERED") <= static_cast<float> (textArea.getWidth());
            ui::hw::drawLabel (g, fits ? "OUTPUT ALTERED" : "ALTERED", textArea, juce::Justification::centredLeft, colours::bad, 9.0f);
        }

        for (const auto& group : groups)
        {
            ui::hw::drawLabel (g, group.name, group.labelBounds.withTrimmedLeft (0), juce::Justification::centredLeft, colours::dim.withAlpha (0.8f), 9.0f);
            g.setColour (juce::Colours::black.withAlpha (0.45f)); // a groove under the group's name
            g.drawHorizontalLine (group.labelBounds.getBottom() - 1, static_cast<float> (group.labelBounds.getX() + 56), static_cast<float> (group.labelBounds.getRight()));
        }
        g.setFont (ui::labelFont (10.5f));
        g.setColour (colours::text);
        for (int i = 0; i < themis::kNumSources; ++i)
            g.drawText (juce::String (themis::sourceName (static_cast<themis::Source> (i))).toUpperCase(), nameBounds[static_cast<size_t> (i)], juce::Justification::centredLeft);
        g.drawText ("STREAM", previewName, juce::Justification::centredLeft);
        g.drawText ("REF", refName, juce::Justification::centredLeft);
        g.setFont (ui::lcdFont (9.5f));
        g.setColour (colours::amber);
        g.drawFittedText (shownCompare.upToFirstOccurrenceOf ("\n", false, false), previewName.withTrimmedLeft (44), juce::Justification::centredLeft, 1, 0.8f);
        g.drawFittedText (shownCompare.fromFirstOccurrenceOf ("\n", false, false), refName.withTrimmedLeft (28), juce::Justification::centredLeft, 1, 0.8f);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced (10, 6);
        titleBounds = r.removeFromTop (kTitleHeight);
        clear.setBounds (titleBounds.removeFromRight (46).reduced (0, 1));
        alertBounds = titleBounds.withTrimmedLeft (juce::roundToInt (juce::GlyphArrangement::getStringWidth (ui::labelFont(), "AUDITION")) + 12);

        // A button fills its row but for a 1 px gap under it (12 px high: the smallest a control may be, see plugin_smoke's audit).
        const auto button = [] (juce::Rectangle<int> slot) { return slot.reduced (1, 0).withTrimmedBottom (1); };
        // Fit the three groups (a label row each, then one row per source) into what is left.
        const int labelRows = static_cast<int> (groups.size()), rows = themis::kNumSources + 2;
        const int rowH = juce::jlimit (13, 24, (r.getHeight() - labelRows * kLabelHeight) / rows);
        int i = 0;
        for (auto& group : groups)
        {
            group.labelBounds = r.removeFromTop (kLabelHeight);
            if (group.count == 0) // COMPARE: the streaming preview, then the reference
            {
                auto row = r.removeFromTop (rowH);
                preview.setBounds (button (row.removeFromRight (kButtonWidth * 2)));
                previewName = row;
                row = r.removeFromTop (rowH);
                ab.setBounds (button (row.removeFromRight (kButtonWidth)));
                load.setBounds (button (row.removeFromRight (kButtonWidth)));
                refName = row;
                continue;
            }
            for (int n = 0; n < group.count; ++n, ++i)
            {
                auto row = r.removeFromTop (rowH);
                mute[static_cast<size_t> (i)].setBounds (button (row.removeFromRight (kButtonWidth)));
                solo[static_cast<size_t> (i)].setBounds (button (row.removeFromRight (kButtonWidth)));
                nameBounds[static_cast<size_t> (i)] = row;
            }
        }
    }

    void removeReference() { proc.clearReference(); update(); }

    // Two lines: what the preview does, and which reference is loaded and how it is matched.
    juce::String compareText() const
    {
        juce::String first = proc.streamingPreview() ? gui::signedDb (proc.previewGainDb()) : juce::String (proc.deliveryLufs(), 0) + " LUFS";
        juce::String second = "--";
        if (proc.hasReference())
        {
            const auto g = proc.referenceGain();
            second = proc.whyReferenceIsOff().isNotEmpty() ? "Can't play " + proc.referenceName() : proc.referenceName() + " " + gui::signedDb (g.db) + (g.capped ? "!" : "");
        }
        return first + "\n" + second;
    }

private:
    static constexpr int kTitleHeight = 18, kLabelHeight = 13, kButtonWidth = 34;

    struct Group
    {
        const char* name;
        int count;
        juce::Rectangle<int> labelBounds {};
    };

    // What each source is, for the tooltips.
    static juce::String describe (themis::Source s)
    {
        if (s == themis::Source::mid)
            return "the centre, (L + R) / 2: what a mono sum keeps";
        if (s == themis::Source::side)
            return "what differs between the channels, (L - R) / 2: what a mono sum loses (silent for a mono signal)";
        if (s == themis::Source::left || s == themis::Source::right)
            return s == themis::Source::left ? "the left channel (played on both sides)" : "the right channel (played on both sides)";
        const int band = static_cast<int> (s) - themis::kFirstBandSource;
        const auto& range = themis::kAuditionRanges[band];
        return "the " + juce::String (pdsp::bands::kBands[static_cast<size_t> (band)].title) + " band, " + gui::hzText (range.loHz) + " - "
               + gui::hzText (range.hiHz) + ": " + pdsp::bands::kBands[static_cast<size_t> (band)].role;
    }

    void setup (juce::TextButton& b, const juce::String& text, juce::Colour on, const juce::String& tip, std::function<void()> onClick)
    {
        b.setButtonText (text);
        b.setClickingTogglesState (false);
        b.setColour (juce::TextButton::buttonOnColourId, on.darker (0.15f));
        b.setTooltip (tip + ". Changes what you hear only; the measurements always see the input.");
        b.onClick = std::move (onClick);
        addAndMakeVisible (b);
    }

    // With a reference loaded LOAD is a menu, since it can also be removed.
    void loadClicked()
    {
        if (!proc.hasReference())
        {
            chooseReference();
            return;
        }
        juce::PopupMenu menu;
        menu.addItem (1, "Choose another track...");
        menu.addItem (2, "Remove the reference");
        menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&load), [safe = juce::Component::SafePointer<AuditionPanel> (this)] (int chosen) {
            if (safe == nullptr)
                return;
            if (chosen == 1)
                safe->chooseReference();
            else if (chosen == 2)
                safe->removeReference();
        });
    }

    void chooseReference()
    {
        chooser = std::make_unique<juce::FileChooser> ("Load a reference track", juce::File(), "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3;*.m4a");
        chooser->launchAsync (juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles, [this] (const juce::FileChooser& fc) {
            const auto file = fc.getResult();
            if (file == juce::File())
                return;
            juce::Component::SafePointer<AuditionPanel> safe (this);
            proc.loadReference (file, [safe] (const juce::String& error) {
                if (safe == nullptr)
                    return;
                if (error.isNotEmpty())
                    juce::AlertWindow::showMessageBoxAsync (juce::MessageBoxIconType::WarningIcon, "Reference", error);
                safe->update();
            });
        });
    }

    void toggle (themis::Source source, bool isSolo)
    {
        auto sw = proc.auditionSwitches();
        (isSolo ? sw.solo : sw.mute) ^= themis::Switches::bit (source);
        proc.setAudition (sw);
        update();
    }

    ThemisProcessor& proc;
    std::array<juce::TextButton, themis::kNumSources> solo, mute;
    juce::TextButton clear, preview, load, ab;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::Rectangle<int> previewName, refName;
    juce::String shownCompare, refTip, shownProblem;
    std::array<juce::Rectangle<int>, themis::kNumSources> nameBounds {};
    juce::Rectangle<int> titleBounds, alertBounds;
    std::array<Group, 4> groups { { { "IMAGE", 2 }, { "CHANNELS", 2 }, { "RANGES", themis::kNumAuditionRanges }, { "COMPARE", 0 } } };
    bool active = false;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AuditionPanel)
};
