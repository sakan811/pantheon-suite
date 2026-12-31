// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Checks the editor: it builds, paints and resizes, its notes, plan, controls and text contrast, and it writes the README pictures.
#include "support.h"

// Every tab of the two history graphs, stacked: the level graph (BANDS, MID / SIDE looking at the low range, LEFT / RIGHT,
// PEAKS, CREST, LOUDNESS, SPECTROGRAM) on the left and the fundamental graph (BALANCE, LEVELS, PITCH) on the right. Leaves the panels on their first tab.
static juce::Image renderGraphs (juce::Component& editor)
{
    gui::HistoryPanel *level = nullptr, *fundamental = nullptr;
    for (auto* child : editor.getChildren())
    {
        if (auto* p = dynamic_cast<gui::LevelView*> (child))
            level = p;
        else if (auto* f = dynamic_cast<gui::FundamentalView*> (child))
            fundamental = f;
    }
    if (level == nullptr || fundamental == nullptr)
        return {};

    const auto snapshot = [] (gui::HistoryPanel& panel, int tab, int column) {
        panel.selectTab (tab);
        panel.selectColumn (column);
        panel.update();
        return panel.createComponentSnapshot (panel.getLocalBounds(), true, 1.0f);
    };
    constexpr int kGap = 8;
    const int levelTabs[] = { 0, 1, 2, 3, 4, 5, 6 }, levelColumns[] = { themis::kAllRanges, 0, themis::kAllRanges, themis::kAllRanges, themis::kAllRanges, themis::kAllRanges, themis::kAllRanges };
    const int fundamentalTabs[] = { 0, 1, 2 };
    const int levelCount = static_cast<int> (std::size (levelTabs));
    const int h = level->getHeight(), w = level->getWidth() + kGap + fundamental->getWidth();
    juce::Image out (juce::Image::RGB, w, levelCount * h + (levelCount - 1) * kGap, true);
    juce::Graphics g (out);
    g.fillAll (colours::background);
    for (int i = 0; i < levelCount; ++i)
        g.drawImageAt (snapshot (*level, levelTabs[i], levelColumns[i]), 0, i * (h + kGap));
    for (int i = 0; i < 3; ++i)
        g.drawImageAt (snapshot (*fundamental, fundamentalTabs[i], themis::kAllRanges), level->getWidth() + kGap, i * (h + kGap));
    snapshot (*level, 0, themis::kAllRanges);
    snapshot (*fundamental, 0, themis::kAllRanges);
    return out;
}

// Clicks along a row of a graph and reports which tabs and range chips answered (the hit areas are laid out by the panel).
static void clickAlong (gui::HistoryPanel& panel, float y, float fromX, std::set<int>& tabs, std::set<int>& columns)
{
    for (float x = fromX; x < static_cast<float> (panel.getWidth()); x += 3.0f)
    {
        const juce::Point<float> pos (x, y);
        const auto now = juce::Time::getCurrentTime();
        const juce::MouseEvent e (juce::Desktop::getInstance().getMainMouseSource(), pos, juce::ModifierKeys(), 0.0f, 0.0f, 0.0f, 0.0f, 0.0f, &panel, &panel, now, pos, now, 1, false);
        const int tabBefore = panel.selectedTab(), columnBefore = panel.selectedColumn();
        panel.mouseDown (e);
        if (panel.selectedTab() != tabBefore)
            tabs.insert (panel.selectedTab());
        if (panel.selectedColumn() != columnBefore)
            columns.insert (panel.selectedColumn());
    }
}

// ---- the control audit and the contrast of the text (the editor at its design size, 100 %) ----
// A control is every visible, enabled component that takes a mouse click, plus the chips and tabs the panels paint (they are not
// components). FAILS only below the floor: narrower than 20 px or lower than 12 px (the AUDITION panel's S/M buttons are the
// smallest hardware-layout controls). Below the 24 x 24 px target of WCAG 2.5.8 is listed as INFO, not as a failure.
static constexpr int kControlFloorWidth = 20, kControlFloorHeight = 12, kControlTargetPx = 24;
// WCAG 2.x contrast: FAIL below the floor for any text used for numbers or captions, INFO below the AA level for normal text.
static constexpr double kContrastFloor = 3.0, kContrastAA = 4.5;

struct AuditedControl
{
    juce::String kind, label;
    juce::Rectangle<int> area; // in the editor's coordinates
};

// Visible up to the editor (which is never put on a desktop here, so its own flag is not asked), and enabled.
static bool shownAndEnabled (const juce::Component& c, const juce::Component& root)
{
    for (auto* p = &c; p != nullptr && p != &root; p = p->getParentComponent())
        if (!p->isVisible())
            return false;
    return c.isEnabled();
}

static juce::String kindOfControl (const juce::Component& c)
{
    if (dynamic_cast<const ui::Toggle*> (&c) != nullptr) return "toggle";
    if (dynamic_cast<const ui::Choice*> (&c) != nullptr) return "choice";
    if (dynamic_cast<const juce::Button*> (&c) != nullptr) return "button";
    if (dynamic_cast<const juce::ComboBox*> (&c) != nullptr) return "combo";
    if (dynamic_cast<const juce::Slider*> (&c) != nullptr) return "slider";
    if (dynamic_cast<const ui::Knob*> (&c) != nullptr) return "knob";
    if (dynamic_cast<const ui::ResizeGrips*> (&c) != nullptr) return "grip";
    return {};
}

static void collectControls (juce::Component& c, const juce::Component& root, std::vector<AuditedControl>& out)
{
    const auto kind = kindOfControl (c);
    if (kind.isNotEmpty() && shownAndEnabled (c, root))
    {
        auto* button = dynamic_cast<juce::Button*> (&c);
        auto* combo = dynamic_cast<juce::ComboBox*> (&c);
        juce::String label = button != nullptr ? button->getButtonText() : combo != nullptr ? combo->getText() : c.getName();
        if (label.isEmpty())
            if (auto* tip = dynamic_cast<juce::SettableTooltipClient*> (&c))
                label = tip->getTooltip();
        out.push_back ({ kind, label, root.getLocalArea (&c, c.getLocalBounds()) });
    }
    for (auto* child : c.getChildren())
        collectControls (*child, root, out);
}

// A chip or tab the panel paints: its area is in the panel's coordinates, so it is moved into the editor's.
static void pushPainted (const char* kind, const char* panelName, juce::Rectangle<int> area, const juce::Component& root,
                         const juce::Component& panel, std::vector<AuditedControl>& out)
{
    out.push_back ({ kind, panelName, root.getLocalArea (&panel, area) });
}

static double relativeLuminance (juce::Colour c)
{
    const auto lin = [] (float v) { return v <= 0.03928f ? v / 12.92f : std::pow ((v + 0.055f) / 1.055f, 2.4f); };
    return 0.2126 * lin (c.getFloatRed()) + 0.7152 * lin (c.getFloatGreen()) + 0.0722 * lin (c.getFloatBlue());
}

static double contrastRatio (juce::Colour a, juce::Colour b)
{
    const double la = relativeLuminance (a), lb = relativeLuminance (b);
    return (std::max (la, lb) + 0.05) / (std::min (la, lb) + 0.05);
}

void editorChecks (Smoke& smoke)
{
    ThemisProcessor& proc = smoke.proc;
    const double fs = smoke.fs;
    const int argc = smoke.argc;
    char** const argv = smoke.argv;

    std::printf ("[6] editor builds, paints and survives resizing\n");
    {
        // The screenshot: a built-in target (like a real session) and the demo programme, which has 0.5 ms of channel delay.
        auto* target = proc.apvts.getParameter (params::target);
        target->setValueNotifyingHost (target->convertTo0to1 (static_cast<float> (params::kDefaultTarget)));
        auto* avg = proc.apvts.getParameter (params::avgTime);
        avg->setValueNotifyingHost (avg->convertTo0to1 (static_cast<float> (params::kDefaultAvgTime)));
        auto* deviceParam = proc.apvts.getParameter (params::device);
        deviceParam->setValueNotifyingHost (deviceParam->convertTo0to1 (1.0f)); // Phone speaker: the screenshots show a device
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle(); // the reset is applied by the worker; audio pushed before that would be discarded
        runDemoProgramme (proc, 45.0, fs, 512, 0.0005);
        settle();
        themis::PhaseBands ph {};
        CHECK (proc.readPhase (ph));
        const auto phase = themis::analysePhase (ph);
        CHECK (phase.cause == themis::PhaseCause::delay && std::abs (phase.delayMs - 0.5f) < 0.05f, "demo programme: cause %d, delay %.2f ms",
               static_cast<int> (phase.cause), phase.delayMs);
        themis::ClipTotals clipTotals;
        CHECK (proc.readClip (clipTotals));
        CHECK (clipTotals.clipEvents > 100 && clipTotals.truePeakDb < 0.0f, "demo programme: %llu clips, true peak %.2f dBTP",
               static_cast<unsigned long long> (clipTotals.clipEvents), clipTotals.truePeakDb);
        {
            const auto frames = recentFrames (proc);
            const auto bass = themis::history::analyseBass (frames.data(), static_cast<int> (frames.size()));
            const auto peaks = themis::history::analysePeaks (frames.data(), static_cast<int> (frames.size()));
            const auto width = themis::history::analyseWidth (frames.data(), static_cast<int> (frames.size()), 0);
            const auto balance = themis::history::analyseBalance (frames.data(), static_cast<int> (frames.size()), themis::kAllRanges);
            for (int c = 1; c < themis::kNumEnergyRanges; ++c)
            {
                const auto w = themis::history::analyseWidth (frames.data(), static_cast<int> (frames.size()), c);
                std::printf ("    %s width: side %+.1f dB against mid, a mono sum loses %.1f dB\n", themis::energyColumnName (c), w.sideMinusMidDb, w.monoLossDb);
            }
            std::printf ("    bass %.0f-%.0f Hz, %d clipped frames, low-end width S-M %.1f dB, left-right %.2f dB\n", bass.lowHz, bass.highHz,
                         peaks.clippedFrames, width.sideMinusMidDb, balance.leftMinusRightDb);
            CHECK (bass.have && peaks.have && peaks.clippedFrames > 3 && peaks.clippedFrames < 90 && peaks.level == themis::Level::bad);
            CHECK (balance.have && std::abs (balance.leftMinusRightDb - 1.0f) < 0.4f);
            const auto crest = themis::history::analyseCrest (frames.data(), static_cast<int> (frames.size()));
            std::printf ("    crest over time: median %.1f dB\n", crest.medianDb);
            CHECK (crest.have && crest.medianDb > 0.0f, "the CREST tab should have a verdict on the demo programme");
            const auto loud = themis::history::analyseLoudness (frames.data(), static_cast<int> (frames.size()), proc.deliveryLufs());
            std::printf ("    loudness over time against %.0f LUFS: %.0f %% within %.0f LU, %.0f %% above, %.0f %% below; spread %.1f LU\n",
                         proc.deliveryLufs(), loud.withinShare * 100.0f, themis::history::kLoudnessZoneLu, loud.aboveShare * 100.0f,
                         loud.belowShare * 100.0f, loud.spreadLu);
            CHECK (loud.have && std::abs (loud.withinShare + loud.aboveShare + loud.belowShare - 1.0f) < 1e-4f, "the LOUDNESS tab should have a verdict on the demo programme");
        }
        std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
        CHECK (editor != nullptr);
        if (editor != nullptr)
        {
            editor->setSize (kEditorWidth, kEditorHeight);
            pump (700); // let the 30 Hz timer pull data and the plan refresh
            AdvicePanel* plan = nullptr;
            AuditionPanel* auditionPanel = nullptr;
            for (auto* child : editor->getChildren())
            {
                plan = plan != nullptr ? plan : dynamic_cast<AdvicePanel*> (child);
                auditionPanel = auditionPanel != nullptr ? auditionPanel : dynamic_cast<AuditionPanel*> (child);
            }
            CHECK (plan != nullptr && auditionPanel != nullptr);
            if (plan != nullptr)
            {
                plan->toggleSnapshot();
                std::unique_ptr<juce::AudioProcessorEditor> again (proc.createEditor()); // the window closed and opened again
                AdvicePanel* reopened = nullptr;
                for (auto* child : again->getChildren())
                    reopened = reopened != nullptr ? reopened : dynamic_cast<AdvicePanel*> (child);
                CHECK (plan->hasSnapshot() && reopened != nullptr && reopened->hasSnapshot(), "SNAP outlives the window");
                plan->toggleSnapshot();
            }
            {
                // LEARN and Load ask before they replace the custom curve, the only one there is.
                ThemisProcessor own;
                std::unique_ptr<juce::AudioProcessorEditor> ownEditor (own.createEditor());
                auto* window = dynamic_cast<ThemisEditor*> (ownEditor.get());
                CHECK (window != nullptr);
                if (window != nullptr)
                {
                    int asked = 0, went = 0;
                    bool yes = false;
                    window->confirm = [&] (const juce::String&, std::function<void (bool)> answer) { ++asked; answer (yes); };
                    window->beforeReplacingCurve ([&] { ++went; });
                    CHECK (asked == 0 && went == 1, "without a custom curve nobody is asked");
                    own.setCustomCurve (themis::TargetCurve::builtIns()[1], true);
                    for (const auto* name : { "Learn from tracks...", "Load curve" })
                        for (auto* child : ownEditor->getChildren())
                            if (auto* b = dynamic_cast<juce::TextButton*> (child); b != nullptr && b->getButtonText() == name)
                                b->onClick();
                    CHECK (asked == 2 && !window->choosing() && own.activeTarget().name == themis::TargetCurve::builtIns()[1].name, "LEARN and Load ask first, and Cancel changes nothing (%d asked)", asked);
                    yes = true;
                    window->beforeReplacingCurve ([&] { ++went; });
                    CHECK (asked == 3 && went == 2, "Replace goes on");
                    window->installingCurve ([&] { ++went; });
                    CHECK (asked == 3 && went == 3, "asked once, not again when the file is chosen");
                    own.setCustomCurve (themis::TargetCurve::builtIns()[2], true); // a learned one arrives while the chooser is open
                    yes = false;
                    window->installingCurve ([&] { ++went; });
                    CHECK (asked == 4 && went == 3, "a curve that came since the question is asked about too");
                }
            }
            {
                // UNDO / REDO and A / B: the settings, and the one custom curve, which is not a parameter.
                ThemisProcessor own;
                std::unique_ptr<juce::AudioProcessorEditor> ownEditor (own.createEditor());
                auto* window = dynamic_cast<ThemisEditor*> (ownEditor.get());
                CHECK (window != nullptr);
                if (window != nullptr)
                {
                    auto& undo = window->undoControls();
                    auto& ab = window->abControls();
                    bool clear = undo.isVisible() && ab.isVisible() && window->getLocalBounds().contains (undo.getBounds()) && window->getLocalBounds().contains (ab.getBounds());
                    for (auto* mine : std::initializer_list<juce::Component*> { &undo, &ab, &window->presetControl() })
                        for (auto* child : window->getChildren())
                            if (child != mine && child->isVisible() && dynamic_cast<ui::ResizeGrips*> (child) == nullptr && dynamic_cast<juce::TooltipWindow*> (child) == nullptr)
                                clear = clear && !child->getBounds().intersects (mine->getBounds());
                    CHECK (clear, "UNDO / REDO and A / B are in the window and overlap nothing");

                    const auto target = [&] { return own.paramReader.value (params::target); };
                    const auto tolerance = [&] { return own.paramReader.value (params::tolerance); };
                    const auto setTolerance = [&] (float v) {
                        auto* p = own.apvts.getParameter (params::tolerance);
                        ui::beginUndoStep (own.apvts);
                        p->beginChangeGesture();
                        p->setValueNotifyingHost (p->convertTo0to1 (v));
                        p->endChangeGesture();
                    };
                    const float firstTarget = target();
                    const auto& curves = themis::TargetCurve::builtIns();
                    own.setCustomCurve (curves[1], true);
                    own.setCustomCurve (curves[2], true);
                    CHECK (own.activeTarget().name == curves[2].name);
                    undo.undo();
                    CHECK (own.hasCustomCurve() && own.activeTarget().name == curves[1].name, "UNDO brings the replaced custom curve back");
                    undo.undo();
                    CHECK (!own.hasCustomCurve() && target() == firstTarget, "... and the next one the target chosen before the first, without a curve");
                    undo.redo();
                    CHECK (own.hasCustomCurve() && own.activeTarget().name == curves[1].name, "REDO sets it and selects it again");
                    const auto press = [&] (int mods) { return undo.handleKey (juce::KeyPress ('Z', juce::ModifierKeys (mods), 0)); };
                    CHECK (press (juce::ModifierKeys::commandModifier) && !own.hasCustomCurve(), "Cmd+Z undoes");
                    CHECK (press (juce::ModifierKeys::commandModifier | juce::ModifierKeys::shiftModifier) && own.hasCustomCurve(), "... and Shift+Cmd+Z brings it again");
                    undo.undoSwitch().onClick();
                    CHECK (!own.hasCustomCurve(), "the UNDO button does the same");
                    undo.redoSwitch().onClick();
                    CHECK (own.hasCustomCurve() && own.activeTarget().name == curves[1].name, "... and the REDO button");
                    {
                        // A real knob: a drag, in several moves, is one step.
                        juce::Slider* knob = nullptr;
                        const float before = tolerance();
                        std::function<void (juce::Component&)> look = [&] (juce::Component& c) {
                            for (auto* child : c.getChildren())
                            {
                                if (auto* s = dynamic_cast<juce::Slider*> (child); s != nullptr && s->isVisible() && std::abs (s->getValue() - static_cast<double> (before)) < 0.001 && s->getMaximum() < 10.0 && s->getMinimum() > 0.0)
                                    knob = s;
                                look (*child);
                            }
                        };
                        look (*window);
                        CHECK (knob != nullptr, "(the TOLERANCE knob is found)");
                        if (knob != nullptr)
                        {
                            ui::flushUndo (own.apvts);
                            if (knob->onDragStart)
                                knob->onDragStart();
                            {
                                const juce::Slider::ScopedDragNotification drag (*knob);
                                for (const double v : { 1.1, 1.2, 1.3 })
                                    knob->setValue (v, juce::sendNotificationSync);
                            }
                            CHECK (std::abs (tolerance() - 1.3f) < 0.011f);
                            undo.undo();
                            CHECK (std::abs (tolerance() - before) < 0.001f && own.hasCustomCurve(), "a drag of a knob is one step, and takes nothing else back (%.2f)", tolerance());
                        }
                    }
                    own.selectTarget (3);
                    undo.undo();
                    CHECK (own.activeTarget().name == curves[1].name, "CLOSEST is one step");

                    setTolerance (1.5f);
                    ab.button (1).onClick();
                    setTolerance (0.7f);
                    ab.button (0).onClick();
                    CHECK (std::abs (tolerance() - 1.5f) < 0.01f && own.ab.active() == 0, "A brings back what was set in A (%.2f)", tolerance());
                    ab.button (1).onClick();
                    CHECK (std::abs (tolerance() - 0.7f) < 0.01f && own.ab.active() == 1, "... and B what was set in B (%.2f)", tolerance());
                    juce::MemoryBlock blob;
                    own.getStateInformation (blob);
                    ThemisProcessor opened;
                    opened.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
                    CHECK (opened.ab.active() == 1 && !opened.undo.canUndo(), "a session keeps the active slot and starts with nothing to undo");
                    if (auto xml = juce::AudioProcessor::getXmlFromBinary (blob.getData(), static_cast<int> (blob.getSize())))
                    {
                        CHECK (xml->hasAttribute ("abSlot"));
                        xml->removeAttribute ("abSlot"); // a session from before A / B
                        juce::MemoryBlock old;
                        juce::AudioProcessor::copyXmlToBinary (*xml, old);
                        opened.setStateInformation (old.getData(), static_cast<int> (old.getSize()));
                        CHECK (opened.ab.active() == 0 && !opened.undo.canUndo(), "a session from before A / B opens on A");
                    }
                    undo.undo();
                    CHECK (std::abs (tolerance() - 1.5f) < 0.01f && own.ab.active() == 0, "UNDO takes back the switch, the slot with it");
                }
            }
            {
                // Presets: Default and the user's own. The curve is not a parameter: a preset with the target Custom uses the one that is loaded.
                ui::checks::userPresets<ThemisProcessor, ThemisEditor> ([] (bool ok, const juce::String& what) { CHECK (ok, "%s", what.toRawUTF8()); },
                                                                        [] (ThemisProcessor& p) -> ui::UserPresets& { return p.programs.user; },
                                                                        [] (ThemisEditor& e) -> ui::PresetBox& { return e.presetControl(); }, params::tolerance, params::resetOnPlay);
                ThemisProcessor own;
                const auto& curves = themis::TargetCurve::builtIns();
                own.setCustomCurve (curves[1], true);
                CHECK (own.programs.user.save ("Mine"));
                own.setCustomCurve (curves[2], true);
                own.setCurrentProgram (0);
                CHECK (own.getProgramName (0) == "Default" && own.paramReader.value (params::target) == static_cast<float> (params::kDefaultTarget) && own.hasCustomCurve(), "Default selects its target and leaves the custom curve");
                CHECK (own.programs.user.apply ("Mine") && own.activeTarget().name == curves[2].name, "a preset with the target Custom uses the curve that is loaded, not the one it was saved with");

                juce::MemoryBlock blob;
                own.getStateInformation (blob);
                auto xml = juce::AudioProcessor::getXmlFromBinary (blob.getData(), static_cast<int> (blob.getSize()));
                xml->removeAttribute ("program"); // a session from before the presets
                xml->removeAttribute ("userPreset");
                juce::AudioProcessor::copyXmlToBinary (*xml, blob);
                ThemisProcessor opened;
                opened.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
                CHECK (ui::checks::same (ui::checks::settingsOf (opened), ui::checks::settingsOf (own)) && opened.programs.user.current().isEmpty(), "a session from before the presets opens with its own settings");
            }
            {
                // CLOSEST before 20 s of audio, and with no signal at all: it says so and changes nothing.
                ThemisProcessor early;
                early.setRateAndBufferSizeDetails (fs, 512);
                early.prepareToPlay (fs, 512);
                std::unique_ptr<juce::AudioProcessorEditor> earlyEditor (early.createEditor());
                auto* earlyThemis = dynamic_cast<ThemisEditor*> (earlyEditor.get());
                CHECK (earlyThemis != nullptr);
                if (earlyThemis != nullptr)
                {
                    const float before = early.paramReader.value (params::target);
                    earlyThemis->closest().onClick();
                    CHECK (earlyThemis->statusText() == "Play at least 20 s first", "no signal: \"%s\"", earlyThemis->statusText().toRawUTF8());
                    CHECK (early.paramReader.value (params::target) == before, "no signal: the target is unchanged");
                    runAudio (early, 10.0, fs, 512, 0.3f, 5);
                    settle();
                    earlyThemis->closest().onClick();
                    CHECK (earlyThemis->statusText() == "Play at least 20 s first", "10 s: \"%s\"", earlyThemis->statusText().toRawUTF8());
                    CHECK (early.paramReader.value (params::target) == before, "10 s: the target is unchanged");
                }
            }
            {
                // A sound without a mid has no tonal curve however long it plays: the reason is said, not "play first".
                ThemisProcessor opposite;
                opposite.setRateAndBufferSizeDetails (fs, 512);
                opposite.prepareToPlay (fs, 512);
                const auto l = pinkNoise (static_cast<size_t> (21.0 * fs), 5, 0.3f);
                auto r = l;
                for (auto& v : r) v = -v;
                runBlocks (opposite, l.data(), r.data(), l.size(), 512);
                settle();
                std::unique_ptr<juce::AudioProcessorEditor> oppositeEditor (opposite.createEditor());
                if (auto* e = dynamic_cast<ThemisEditor*> (oppositeEditor.get()))
                {
                    e->closest().onClick();
                    CHECK (e->statusText() == "No tonal curve: left and right are out of phase.", "out of phase: \"%s\"", e->statusText().toRawUTF8());
                }
                // What a mono sum loses is known all the same. The plan has the one thing to do, not the cuts to the side that would silence the sound.
                const auto in = opposite.masterInputs();
                CHECK (!in.haveCurve && in.translation.haveFold && in.translation.monoLossDb > 60.0f && in.translation.lowMonoLossDb > 60.0f && in.translation.worstBand >= 0,
                       "a sound with no mid: %.1f dB lost in mono, %.1f dB in the low end", in.translation.monoLossDb, in.translation.lowMonoLossDb);
                const auto plan = themis::advise (in);
                int phaseItems = 0, sideItems = 0;
                for (const auto& i : plan.items)
                {
                    phaseItems += i.topic == themis::Topic::phase ? 1 : 0;
                    sideItems += i.topic == themis::Topic::monoFold || i.topic == themis::Topic::lowEndMono ? 1 : 0;
                }
                CHECK (phaseItems == 1 && sideItems == 0, "a sound with no mid: %d phase items, %d that cut the side", phaseItems, sideItems);
            }
            {
                // Usage notes: what the status window says about how the plugin is being used.
                const auto has = [] (const std::vector<ui::Note>& n, const char* word, ui::Severity sev) { return ui::hasNote (n, word, sev); };
                usage::Input fine;
                fine.signal = true; fine.analysedSeconds = 60.0; fine.measurementStarted = true;
                CHECK (usage::notesFor (fine).empty(), "a playing track measured for a minute: nothing to say");
                auto in = fine; in.auditionActive = true;
                CHECK (has (usage::notesFor (in), "AUDITION is engaged", ui::Severity::warning), "audition engaged: a warning");
                in = fine; in.comparing = true;
                CHECK (has (usage::notesFor (in), "COMPARE is on", ui::Severity::warning), "COMPARE on: a warning");
                in = fine; in.signal = false;
                CHECK (has (usage::notesFor (in), "Next: put Themis last in the chain", ui::Severity::info), "no signal: the next step is to put Themis last");
                in = fine; in.measurementStarted = false; in.resetOnPlay = false;
                CHECK (has (usage::notesFor (in), "PRESS RESET TO START", ui::Severity::warning), "signal, no Reset: press Reset to start");
                in = fine; in.analysedSeconds = 5.0;
                CHECK (has (usage::notesFor (in), "20 s", ui::Severity::info), "5 s measured: the plan needs 20 s");
                in = fine; in.auditionActive = true; in.comparing = true; in.signal = false; in.analysedSeconds = 0.0;
                size_t longest = 0;
                for (auto& n : usage::notesFor (in))
                    longest = std::max (longest, n.text.size());
                CHECK (static_cast<int> (longest) <= usage::kMaxChars, "the longest note is %d characters (the status window holds %d)", static_cast<int> (longest), usage::kMaxChars);
                CHECK (usage::notesFor (in).front().severity == ui::Severity::warning, "warnings come first");
                auto* themisEditor = dynamic_cast<ThemisEditor*> (editor.get());
                CHECK (themisEditor != nullptr && themisEditor->guide().isVisible() && usage::guideText().size() > 400
                           && usage::guideText().find ("NOT FOR") != std::string::npos,
                       "the GUIDE button is there and its text says what the plugin is not for");
                if (themisEditor != nullptr)
                {
                    CHECK (! has (themisEditor->notes(), "AUDITION", ui::Severity::warning), "the editor shows no audition warning at first");
                    {
                        // Target Custom with nothing learned or loaded: the status window and the tonal view say Flat is shown.
                        auto* targetParam = proc.apvts.getParameter (params::target);
                        targetParam->setValueNotifyingHost (targetParam->convertTo0to1 (static_cast<float> (params::customTargetIndex())));
                        CHECK (proc.customWithoutCurve() == !proc.hasCustomCurve());
                        if (!proc.hasCustomCurve())
                            CHECK (has (themisEditor->notes(), "No learned curve yet: showing Flat", ui::Severity::warning), "Custom without a curve says Flat is shown");
                        targetParam->setValueNotifyingHost (targetParam->convertTo0to1 (static_cast<float> (params::kDefaultTarget)));
                    }
                    // CLOSEST last in this block, so the screenshot shows the target it selected.
                    {
                        // CLOSEST after the demo programme: the built-in whose shape the measured curve has, selected the way the Target
                        // selector selects it (the host is told: a parameter listener counts the change).
                        struct Notified : juce::AudioProcessorParameter::Listener
                        {
                            int changes = 0;
                            void parameterValueChanged (int, float) override { ++changes; }
                            void parameterGestureChanged (int, bool) override {}
                        };
                        Notified notified;
                        auto* targetParam = proc.apvts.getParameter (params::target);
                        targetParam->addListener (&notified);
                        themis::BandArray measured {};
                        CHECK (themisEditor != nullptr && proc.readSpectrum (measured));
                        if (themisEditor != nullptr && proc.readSpectrum (measured))
                        {
                            const size_t expected = themis::TargetCurve::nearestBuiltIn (measured, fs);
                            themisEditor->closest().onClick();
                            const juce::String wanted = "Closest built-in: " + juce::String (std::string (themis::TargetCurve::builtIns()[expected].name));
                            CHECK (proc.paramReader.value (params::target) == static_cast<float> (expected), "target %.0f, expected %zu", static_cast<double> (proc.paramReader.value (params::target)), expected);
                            CHECK (notified.changes >= 1, "the host hears the change (%d)", notified.changes);
                            CHECK (themisEditor->statusText().startsWith (wanted), "status \"%s\"", themisEditor->statusText().toRawUTF8());
                            CHECK (themisEditor->statusText().endsWith ("A shape match, not a genre detection."), "status \"%s\"", themisEditor->statusText().toRawUTF8());
                            std::printf ("    CLOSEST on the demo programme: %s\n", themisEditor->statusText().toRawUTF8());
                        }
                        targetParam->removeListener (&notified);
                    }
                    themis::Switches sw;
                    sw.solo = 1u;
                    proc.setAudition (sw);
                    CHECK (has (themisEditor->notes(), "AUDITION is engaged", ui::Severity::warning), "an audition engaged in the processor reaches the editor's notes");
                    proc.setAudition (themis::Switches {});
                }
            }
            if (plan != nullptr)
            {
                const auto& advice = plan->currentAdvice();
                std::printf ("    master plan: %d checks, %d passed, %d items\n", advice.checks, advice.passed, static_cast<int> (advice.items.size()));
                for (const auto& item : advice.items)
                    std::printf ("      [%s] %s\n", item.level == themis::Level::bad ? "bad " : "warn", item.headline.c_str());
                CHECK (!advice.measuring && !advice.items.empty());
                {
                    // TEXT: the plan as plain text, the same items in the same order.
                    const auto text = plan->planText().toStdString();
                    CHECK (text.rfind ("Themis master plan", 0) == 0 && text.find ("true-peak ceiling -1.0 dBTP") != std::string::npos, "the plan text names the target and the ceiling");
                    bool allThere = true;
                    int number = 0;
                    for (const auto& item : advice.items)
                        allThere = allThere && text.find (std::to_string (++number) + ". [" + (item.level == themis::Level::bad ? "FIX" : "CHECK") + "] " + item.headline) != std::string::npos;
                    CHECK (allThere, "every item is in the plan text, worst first");
                }
                {
                    // TEXT copies the report: the plan, the readings and the event log. The demo programme clips and has a loud chorus.
                    plan->refresh();
                    const auto report = plan->reportText().toStdString();
                    std::printf ("    check report of the demo programme:\n%s\n", report.c_str());
                    CHECK (report.rfind ("Themis master plan", 0) == 0 && report.find ("\nReadings\n") != std::string::npos, "the report starts with the plan and has the readings");
                    CHECK (report.find ("  CLIP  ") != std::string::npos, "the demo programme's first clip is in the event log");
                    CHECK (report.find ("  LOUD  ") != std::string::npos, "the demo programme's loud chorus is in the event log");
                }
                {
                    // COPY ALL: the whole plan as one text, read back by each reader. The demo clips (a limiter line), has bands and a width
                    // item whose side bell carries its cut, so its width line is left out and the text has no band on the side with a width line.
                    const auto copy = themis::plancopy::copyAll (advice);
                    std::vector<pdsp::LinkBand> bands;
                    pdsp::LinkLimiter limiter;
                    pdsp::LinkWidth wide;
                    CHECK (!copy.empty() && copy.items > 0 && pdsp::link::decode (copy.text, bands) && static_cast<int> (bands.size()) == copy.bands);
                    CHECK (copy.limiters == 1 && pdsp::link::decodeLimiter (copy.text, limiter) && limiter.hasCeiling, "the demo's clipping gives the limiter its ceiling");
                    CHECK (copy.widthItemsLeftOut >= 1 && !pdsp::link::decodeWidth (copy.text, wide), "a width item's width line is not written next to its side bell");
                    CHECK (copy.curves == 0 && copy.text.find ("curve ") == std::string::npos, "the plan carries no target curve");
                    std::printf ("    COPY ALL: %s\n", themis::plancopy::statusText (copy).c_str());
                }
                const auto has = [&] (themis::Topic t) { return std::any_of (advice.items.begin(), advice.items.end(), [t] (const themis::Advice& a) { return a.topic == t; }); };
                CHECK (has (themis::Topic::clipping) && has (themis::Topic::phase), "the demo programme clips and has a channel delay");
                CHECK (has (themis::Topic::width), "the demo programme has a widened top");
                CHECK (has (themis::Topic::harshness), "the demo programme's sibilant bursts show as a harshness item");
                CHECK (has (themis::Topic::resonance), "the demo programme's channel delay leaves a comb peak that reads as a ring");
                CHECK (advice.level() == themis::Level::bad && advice.items.front().level == themis::Level::bad);
                // The loudness readout's hover: the offset to each of the five delivery targets (the chosen one marked), the
                // loudest section, the crest factor and the silence at the edges, all from what has played.
                const auto tip = plan->loudnessTooltipText().toStdString();
                std::printf ("    loudness hover:\n%s\n", tip.c_str());
                CHECK (tip.find ("At -14 LUFS (streaming)") != std::string::npos && tip.find ("At -23 LUFS (broadcast)") != std::string::npos
                           && tip.find ("<- Deliver for") != std::string::npos, "the loudness hover names the offset to all five delivery targets");
                CHECK (tip.find ("loudest 3 s since the Reset sit") != std::string::npos && tip.find ("Crest factor") != std::string::npos
                           && tip.find ("Silence:") != std::string::npos, "the loudness hover has the loudest section, the crest factor and the silence");

                // The HEAR chip of the first item that has one: click it, the buttons follow; click again, they release.
                const auto hear = plan->firstHearable();
                CHECK (hear.active(), "some item should be audible");
                const auto before = proc.auditionSwitches();
                CHECK (!before.active());
                proc.setAudition (hear);
                pump (150);
                CHECK (auditionPanel != nullptr && auditionPanel->isVisible());
                if (argc > 1)
                    std::printf ("    screenshot taken with %s soloed\n", themis::soloText (hear).c_str());
            }
            auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
            CHECK (img.isValid() && img.getWidth() == kEditorWidth && img.getHeight() == kEditorHeight);
            // The control audit (the editor at its design size, before the window is resized): every control's size, and the text contrast.
            {
                std::vector<AuditedControl> controls;
                collectControls (*editor, *editor, controls);
                for (auto* child : editor->getChildren())
                {
                    if (auto* plan = dynamic_cast<AdvicePanel*> (child))
                        for (const auto& chip : plan->chipAreas())
                            pushPainted ("chip", "MASTER PLAN", chip, *editor, *plan, controls);
                    if (auto* panel = dynamic_cast<gui::HistoryPanel*> (child))
                        for (const auto& area : panel->hitAreas())
                            pushPainted ("tab/chip/legend", "GRAPH PANEL", area.toNearestInt(), *editor, *panel, controls);
                }
                int belowFloor = 0;
                std::vector<AuditedControl> small;
                for (const auto& c : controls)
                {
                    if (c.area.getWidth() < kControlFloorWidth || c.area.getHeight() < kControlFloorHeight)
                        ++belowFloor;
                    if (c.area.getWidth() < kControlTargetPx || c.area.getHeight() < kControlTargetPx)
                        small.push_back (c);
                }
                std::printf ("    control audit at 100 %% (%dx%d): %d controls, %d below the %dx%d floor\n", editor->getWidth(), editor->getHeight(),
                             static_cast<int> (controls.size()), belowFloor, kControlFloorWidth, kControlFloorHeight);
                CHECK (belowFloor == 0, "%d controls are narrower than %d px or lower than %d px", belowFloor, kControlFloorWidth, kControlFloorHeight);
                std::printf ("    INFO: %d controls below the WCAG 2.5.8 target of %dx%d px (not a failure):\n", static_cast<int> (small.size()), kControlTargetPx, kControlTargetPx);
                for (const auto& c : small)
                    std::printf ("      %4dx%-3d %-12s %-40s at %d,%d\n", c.area.getWidth(), c.area.getHeight(), c.kind.toRawUTF8(),
                                 c.label.isEmpty() ? "(unnamed)" : c.label.toRawUTF8(), c.area.getX(), c.area.getY());

                // Contrast: the text colours Themis draws numbers and captions in, against the surface they sit on.
                struct Pair { const char* use; juce::Colour text, surface; };
                const Pair pairs[] = {
                    { "silkscreen labels on the faceplate", colours::text, colours::panel },
                    { "engraved captions on the faceplate", colours::dim, colours::panel },
                    { "deep pink read-outs on the glass", colours::highlight, colours::glass },
                    { "deep mauve graph line on the glass", colours::accent, colours::glass },
                    { "dim labels on the glass", colours::dim, colours::glass },
                    { "silkscreen text on the glass", colours::text, colours::glass },
                    { "good verdict text on the glass", colours::forLevel (themis::Level::good), colours::glass },
                    { "warn verdict text on the glass", colours::forLevel (themis::Level::warn), colours::glass },
                    { "bad verdict text on the glass", colours::forLevel (themis::Level::bad), colours::glass },
                    { "good level word on the faceplate", colours::forLevelText (themis::Level::good), colours::panel },
                    { "warn level word on the faceplate", colours::forLevelText (themis::Level::warn), colours::panel },
                    { "bad level word on the faceplate", colours::forLevelText (themis::Level::bad), colours::panel },
                };
                std::printf ("    text contrast (WCAG 2.x, relative luminance; floor %.1f:1, AA %.1f:1):\n", kContrastFloor, kContrastAA);
                for (const auto& p : pairs)
                {
                    const double ratio = contrastRatio (p.text, p.surface);
                    std::printf ("      %5.2f:1  %-36s %s on %s\n", ratio, p.use, p.text.toDisplayString (false).toRawUTF8(), p.surface.toDisplayString (false).toRawUTF8());
                    CHECK (ratio >= kContrastFloor, "%s is %.2f:1, below the floor", p.use, ratio);
                    if (ratio < kContrastAA)
                        std::printf ("      INFO: below %.1f:1 (known, see the README's Limitations)\n", kContrastAA);
                }
            }
            if (argc > 1)
                CHECK (writePng (img, argv[1]));
            for (auto* child : editor->getChildren())
                if (auto* panel = dynamic_cast<gui::HistoryPanel*> (child))
                {
                    std::set<int> tabs, columns;
                    panel->selectTab (0);
                    clickAlong (*panel, 16.0f, 4.0f, tabs, columns); // the title row: the tabs on the left...
                    CHECK (tabs.count (1) == 1 && tabs.count (2) == 1, "clicking the tabs should select them");
                    if (dynamic_cast<gui::LevelView*> (panel) != nullptr)
                        CHECK (tabs.count (4) == 1 && tabs.count (5) == 1 && tabs.count (6) == 1, "the CREST, LOUDNESS and SPECTROGRAM tabs can be clicked");
                    if (dynamic_cast<gui::LevelView*> (panel) != nullptr)
                    {
                        panel->selectTab (1); // ...and, on a tab that has them, the range chips on the right (the tab row ends before 70 %)
                        clickAlong (*panel, 16.0f, static_cast<float> (panel->getWidth()) * 0.7f, tabs, columns);
                        CHECK (columns.size() >= 4, "clicking the range chips should select %d ranges", static_cast<int> (columns.size()));
                    }
                    panel->selectTab (0);
                    panel->selectColumn (themis::kAllRanges);
                }
            proc.setAudition ({}); // the graphs are shown without it
            pump (100);
            const auto graphs = renderGraphs (*editor);
            CHECK (graphs.isValid());
            if (argc > 2 && graphs.isValid())
                CHECK (writePng (graphs, argv[2]));
            // HOLD CURVE: keep the demo programme's curve, measure something else, and the tonal view shows both (docs/hold.png).
            CHECK (proc.holdCurve() && proc.hasHeldCurve());
            proc.resetAnalyzer();
            settle();
            runAudio (proc, 40.0, fs, 512, 0.25f, 77, 0.6f);
            settle();
            pump (400);
            for (auto* child : editor->getChildren())
                if (auto* tonal = dynamic_cast<TonalBalanceView*> (child))
                {
                    tonal->update();
                CHECK (tonal->tiltReport().have && std::isfinite (tonal->tiltReport().differenceDbPerOct), "the tonal view has a tilt against its target");
                    const auto picture = tonal->createComponentSnapshot (tonal->getLocalBounds(), true, 1.0f);
                    CHECK (picture.isValid());
                    if (argc > 3 && picture.isValid())
                        CHECK (writePng (picture, argv[3]));
                }
            proc.releaseHeldCurve();
            editor->setSize (1400, 875);
            CHECK (ui::hasEditorAspect (editor->getWidth(), editor->getHeight()), "the smallest window is 16:10");
            editor->setSize (2080, 1300);
            CHECK (ui::hasEditorAspect (editor->getWidth(), editor->getHeight()), "the largest window is 16:10");
            int gripCount = 0;
            for (auto* child : editor->getChildren())
                if (dynamic_cast<ui::ResizeGrips*> (child) != nullptr)
                    ++gripCount;
            CHECK (gripCount == 1 && editor->getConstrainer()->getFixedAspectRatio() == ui::kEditorAspect, "the window has the kit's four corner handles and keeps 16:10");
            pump (100);
            // Closing the editor ends what only it shows and keeps current: the audition (its panel is the only place it is shown) and the listening aids.
            themis::Switches engaged;
            engaged.solo = themis::Switches::bit (themis::Source::side);
            proc.setAudition (engaged);
            proc.setStreamingPreview (true);
            CHECK (proc.auditionSwitches().active() && proc.streamingPreview());
            editor.reset();
            CHECK (!proc.auditionSwitches().active() && !proc.streamingPreview(), "closing the editor releases the audition and the preview");
        }
    }
}
