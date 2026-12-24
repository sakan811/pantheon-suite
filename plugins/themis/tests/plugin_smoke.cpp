// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Headless smoke test for the JUCE layer: runs the real processor + editor without a host or a display.
//   ThemisSmoke [snapshot.png [graphs.png]]
// The optional second image shows every tab of the two history graphs.
#include "../plugin/Source/PluginEditor.h"
#include "../plugin/Source/PluginProcessor.h"
#include "../../../shared/ui/Tests/PresetChecks.h"

#include <cstdio>
#include <random>
#include <set>
#include <string_view>
#include <thread>

static int failures = 0, checks = 0;
#define CHECK(cond, ...)                                       \
    do                                                         \
    {                                                          \
        ++checks;                                              \
        if (!(cond))                                           \
        {                                                      \
            ++failures;                                        \
            std::printf ("  FAIL line %d: %s  ", __LINE__, #cond); \
            std::printf ("" __VA_ARGS__);                      \
            std::printf ("\n");                                \
        }                                                      \
    } while (0)

static std::vector<float> pinkNoise (size_t n, unsigned seed, float amp)
{
    std::mt19937 rng (seed);
    std::uniform_real_distribution<float> d (-1.0f, 1.0f);
    std::vector<float> v (n);
    double b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    for (auto& x : v)
    {
        const double white = d (rng);
        b0 = 0.99886 * b0 + white * 0.0555179;
        b1 = 0.99332 * b1 + white * 0.0750759;
        b2 = 0.96900 * b2 + white * 0.1538520;
        b3 = 0.86650 * b3 + white * 0.3104856;
        b4 = 0.55000 * b4 + white * 0.5329522;
        b5 = -0.7616 * b5 - white * 0.0168980;
        x = static_cast<float> ((b0 + b1 + b2 + b3 + b4 + b5 + b6 + white * 0.5362) * 0.11 * amp);
        b6 = white * 0.115926;
    }
    return v;
}

// The analysis runs on a worker thread that polls every ~15 ms; give it time to drain what runAudio() queued.
static void settle() { juce::Thread::sleep (150); }

// Feeds a stereo signal through the processor in blocks, as a host would.
static void runBlocks (ThemisProcessor& proc, const float* l, const float* r, size_t total, int block)
{
    juce::AudioBuffer<float> buf (2, block);
    juce::MidiBuffer midi;
    for (size_t pos = 0; pos < total; pos += static_cast<size_t> (block))
    {
        const int n = static_cast<int> (std::min<size_t> (static_cast<size_t> (block), total - pos));
        buf.setSize (2, n, false, false, true);
        buf.copyFrom (0, 0, l + pos, n);
        buf.copyFrom (1, 0, r + pos, n);
        proc.processBlock (buf, midi);
    }
}

// `coherence` mixes the left channel into the right one: 0 = independent channels, 1 = mono.
static void runAudio (ThemisProcessor& proc, double seconds, double fs, int block, float amp, unsigned seed, float coherence = 0.0f)
{
    const size_t total = static_cast<size_t> (seconds * fs);
    const auto l = pinkNoise (total, seed, amp);
    auto r = pinkNoise (total, seed + 1, amp);
    for (size_t i = 0; i < total; ++i)
        r[i] += coherence * (l[i] - r[i]);
    runBlocks (proc, l.data(), r.data(), total, block);
}

// A short programme for the screenshot: a four-note bass line (fundamental + two harmonics, centred, with gaps)
// over pink noise whose right channel is `delaySeconds` late and 1 dB quieter, with a loud "chorus" driven into a hard
// clipper at -1 dBFS, so the phase check, the mono fold, the fundamental, the left/right balance, the clipping check
// and the level graph all have something to show.
static constexpr float kAirGain = 0.02f; // the widened top of the demo programme
// Sibilance-like bursts for the harshness check: every second, a quarter of a second of the widened top swells (the same
// signal, so it sits in 4 - 10 kHz and up).
static constexpr double kSibilanceEverySeconds = 1.0, kSibilanceSeconds = 0.15;
static constexpr float kSibilanceGain = 4.0f; // +12 dB while a burst lasts (more clips against the demo's ceiling)
static void buildDemoProgramme (double seconds, double fs, double delaySeconds, std::vector<float>& l, std::vector<float>& r)
{
    const size_t total = static_cast<size_t> (seconds * fs), delay = static_cast<size_t> (delaySeconds * fs);
    const auto noise = pinkNoise (total, 9, 0.05f);
    const auto air = pinkNoise (total, 21, kAirGain); // differenced twice below, so it sits in the top ranges; opposite on the two sides, so it is all side
    constexpr double notes[] = { 49.0, 55.0, 41.2, 61.7 }, kNoteSeconds = 5.0, kSoundingSeconds = 4.2;
    constexpr double kChorusStart = 33.0, kChorusEnd = 39.0;
    constexpr float kChorusGain = 2.6f, kCeiling = 0.891f /* -1 dBFS */, kRightTrim = 0.891f /* -1 dB */;
    l.resize (total);
    r.resize (total);
    for (size_t i = 0; i < total; ++i)
    {
        const double t = static_cast<double> (i) / fs, phase = 2.0 * juce::MathConstants<double>::pi * notes[static_cast<size_t> (t / kNoteSeconds) % 4] * t;
        const bool sounding = std::fmod (t, kNoteSeconds) < kSoundingSeconds;
        const float bass = sounding ? static_cast<float> (0.30 * std::sin (phase) + 0.12 * std::sin (2.0 * phase) + 0.05 * std::sin (3.0 * phase)) : 0.0f;
        const float gain = t >= kChorusStart && t < kChorusEnd ? kChorusGain : 1.0f;
        const bool sibilant = std::fmod (t, kSibilanceEverySeconds) < kSibilanceSeconds;
        const float wide = (i > 1 ? air[i] - 2.0f * air[i - 1] + air[i - 2] : 0.0f) * (sibilant ? kSibilanceGain : 1.0f);
        l[i] = std::clamp (gain * (bass + noise[i] + wide), -kCeiling, kCeiling);
        r[i] = std::clamp (gain * kRightTrim * (bass + noise[i >= delay ? i - delay : 0] - wide), -kCeiling, kCeiling);
    }
}

static void runDemoProgramme (ThemisProcessor& proc, double seconds, double fs, int block, double delaySeconds)
{
    std::vector<float> l, r;
    buildDemoProgramme (seconds, fs, delaySeconds, l, r);
    const size_t total = l.size();
    // Fed in slices with a pause after each, so the analysis thread keeps up and the history graphs fill like in a host
    // (it skips frames when audio arrives much faster than real time).
    const size_t slice = static_cast<size_t> (2.0 * fs);
    for (size_t pos = 0; pos < total; pos += slice)
    {
        runBlocks (proc, l.data() + pos, r.data() + pos, std::min (slice, total - pos), block);
        settle();
    }
}

static constexpr int kEditorWidth = 1440, kEditorHeight = 900; // the editor's default size, and the size of the README screenshot

static void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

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

static bool writePng (const juce::Image& img, const char* path)
{
    juce::File png (path);
    png.deleteFile();
    juce::PNGImageFormat fmt;
    if (auto out = png.createOutputStream())
        fmt.writeImageToStream (img, *out);
    std::printf ("    snapshot -> %s\n", png.getFullPathName().toRawUTF8());
    return png.existsAsFile();
}

// The newest `n` frames of the history, oldest first.
static std::vector<themis::FrameStats> recentFrames (const ThemisProcessor& proc)
{
    std::vector<themis::FrameStats> frames (themis::FrameHistory::kCapacity);
    frames.resize (static_cast<size_t> (proc.frameHistory().copyRecent (frames.data(), themis::FrameHistory::kCapacity)));
    return frames;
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

static int runFrames (const char* outDir)
{
    constexpr double fs = 48000.0;
    constexpr int kNumFrames = 30;
    ThemisProcessor proc;
    proc.setPlayConfigDetails (2, 2, fs, 512);
    proc.prepareToPlay (fs, 512);

    auto* target = proc.apvts.getParameter (params::target);
    target->setValueNotifyingHost (target->convertTo0to1 (static_cast<float> (params::kDefaultTarget)));
    auto* avg = proc.apvts.getParameter (params::avgTime);
    avg->setValueNotifyingHost (avg->convertTo0to1 (static_cast<float> (params::kDefaultAvgTime)));
    auto* deviceParam = proc.apvts.getParameter (params::device);
    deviceParam->setValueNotifyingHost (deviceParam->convertTo0to1 (1.0f));

    std::vector<float> l, r;
    buildDemoProgramme (45.0, fs, 0.0005, l, r);

    std::unique_ptr<juce::AudioProcessorEditor> editor (proc.createEditor());
    if (editor == nullptr)
        return 1;
    editor->setSize (kEditorWidth, kEditorHeight);

    const juce::String dirArg (outDir);
    const juce::File dir = juce::File::isAbsolutePath (dirArg)
                             ? juce::File (dirArg)
                             : juce::File::getCurrentWorkingDirectory().getChildFile (dirArg);
    dir.createDirectory();

    const size_t slice = l.size() / static_cast<size_t> (kNumFrames);
    bool ok = true;
    for (int f = 0; f < kNumFrames; ++f)
    {
        const size_t pos = static_cast<size_t> (f) * slice;
        const size_t n = (f + 1 == kNumFrames) ? (l.size() - pos) : slice;
        runBlocks (proc, l.data() + pos, r.data() + pos, n, 512);
        settle();
        pump (60);

        auto img = editor->createComponentSnapshot (editor->getLocalBounds(), true, 1.0f);
        const auto path = dir.getChildFile (juce::String::formatted ("frame_%03d.png", f)).getFullPathName();
        ok = writePng (img, path.toRawUTF8()) && ok;
    }
    proc.releaseResources();
    return ok ? 0 : 1;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI juceInit;
    const ui::checks::PresetSandbox sandbox; // no check and no picture reads or writes the user's own presets
    if (argc >= 2 && std::string_view (argv[1]) == "--frames")
    {
        if (argc < 3)
        {
            std::printf ("usage: ThemisSmoke [snapshot.png [graphs.png]] | --frames <dir>\n");
            return 2;
        }
        return runFrames (argv[2]);
    }
    const double fs = 48000.0;

    ThemisProcessor proc;
    proc.setPlayConfigDetails (2, 2, fs, 512);
    proc.prepareToPlay (fs, 512);

    std::printf ("[1] audio passes through untouched, zero latency, curve builds up\n");
    CHECK (proc.getLatencySamples() == 0, "latency=%d", proc.getLatencySamples());
    CHECK (proc.getName() == juce::String (gui::kProjectWord) + " " + gui::kPluginWord, "name %s", proc.getName().toRawUTF8());
    {
        const size_t n = 512;
        const auto l = pinkNoise (n, 1, 0.5f), r = pinkNoise (n, 2, 0.5f);
        juce::AudioBuffer<float> buf (2, static_cast<int> (n));
        juce::MidiBuffer midi;
        buf.copyFrom (0, 0, l.data(), static_cast<int> (n));
        buf.copyFrom (1, 0, r.data(), static_cast<int> (n));
        proc.processBlock (buf, midi);
        bool identical = true;
        for (size_t i = 0; i < n; ++i)
            identical = identical && buf.getSample (0, static_cast<int> (i)) == l[i] && buf.getSample (1, static_cast<int> (i)) == r[i];
        CHECK (identical, "processBlock must not alter the audio");
    }
    {
        themis::BandArray m {};
        runAudio (proc, 14.0, fs, 512, 0.5f, 1);
        settle();
        CHECK (proc.readSpectrum (m), "analyser should have data after 14 s");
        const auto one = static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (1000)));
        const auto eight = static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (8000)));
        std::printf ("    pink noise: %.2f dB @1k, %.2f dB @8k (relative to anchor mean)\n", m[one], m[eight]);
        CHECK (std::abs (m[one]) < 1.5f && std::abs (m[eight]) < 1.5f);
        float crest = 0.0f;
        CHECK (proc.readLowCrest (crest), "low-end crest meter should have data after 14 s");
        std::printf ("    low-end crest of pink noise: %.2f dB\n", crest);
        CHECK (crest > 6.0f && crest < 16.0f, "noise crest factor should be a plausible 8-14 dB");
        themis::bandcrest::Crests bands {};
        CHECK (proc.readBandCrest (bands), "per-band crest should have data after 14 s");
        for (size_t b = 0; b < bands.size(); ++b)
            CHECK (bands[b] > 0.0 && bands[b] < 20.0, "every band of pink noise should have a crest factor");
        std::printf ("    per-band crest of pink noise: %.1f %.1f %.1f %.1f %.1f %.1f dB\n", bands[0], bands[1], bands[2], bands[3], bands[4], bands[5]);
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        CHECK (!proc.readSpectrum (m), "reset should clear the curve");
        CHECK (!proc.readLowCrest (crest), "reset should clear the low-end crest");
        CHECK (!proc.readBandCrest (bands), "reset should clear the per-band crest");
    }

    std::printf ("[1a] audition: Solo / Mute change the output only while engaged; the measurements keep seeing the input\n");
    {
        const size_t n = 4800;
        const auto tone = [&] (double hz) {
            std::vector<float> v (n);
            for (size_t i = 0; i < n; ++i)
                v[i] = static_cast<float> (0.25 * std::sin (2.0 * juce::MathConstants<double>::pi * hz * static_cast<double> (i) / fs));
            return v;
        };
        const auto l = tone (300.0); // a mono signal: soloing the side leaves nothing
        juce::MidiBuffer midi;
        const auto run = [&] (int blocks) {
            juce::AudioBuffer<float> buf (2, static_cast<int> (n));
            for (int b = 0; b < blocks; ++b)
            {
                buf.copyFrom (0, 0, l.data(), static_cast<int> (n));
                buf.copyFrom (1, 0, l.data(), static_cast<int> (n));
                proc.processBlock (buf, midi);
            }
            return buf;
        };
        const auto peak = [&] (const juce::AudioBuffer<float>& b) { return b.getMagnitude (0, 0, static_cast<int> (n)); };

        proc.resetAnalyzer();
        run (1); // applies the reset
        themis::Switches side;
        side.solo = themis::Switches::bit (themis::Source::side);
        proc.setAudition (side);
        CHECK (proc.auditionSwitches() == side);
        const auto soloed = run (3);
        CHECK (peak (soloed) < 1.0e-6f, "soloing the side of a mono signal should be silent, peak %.6f", static_cast<double> (peak (soloed)));
        CHECK (proc.getLatencySamples() == 0);

        proc.setNonRealtime (true); // a render is never altered
        const auto rendered = run (3);
        CHECK (peak (rendered) > 0.24f, "an offline render must ignore the audition, peak %.4f", static_cast<double> (peak (rendered)));
        proc.setNonRealtime (false);

        proc.setAudition ({});
        const auto released = run (3);
        bool identical = true;
        for (size_t i = 0; i < n; ++i)
            identical = identical && released.getSample (0, static_cast<int> (i)) == l[i] && released.getSample (1, static_cast<int> (i)) == l[i];
        CHECK (identical, "releasing every button must restore the input bit for bit");
        proc.resetAnalyzer();
        run (1);
    }

    std::printf ("[1a'] streaming preview and the band hand-off: a loud master is turned down only while the preview is on\n");
    {
        const int n = 4800;
        std::vector<float> loud (static_cast<size_t> (n));
        for (int i = 0; i < n; ++i)
            loud[static_cast<size_t> (i)] = static_cast<float> (0.9 * std::sin (2.0 * juce::MathConstants<double>::pi * 1000.0 * i / fs));
        juce::MidiBuffer midi;
        juce::AudioBuffer<float> buf (2, n);
        const auto run = [&] (int blocks) {
            for (int b = 0; b < blocks; ++b)
            {
                buf.copyFrom (0, 0, loud.data(), n);
                buf.copyFrom (1, 0, loud.data(), n);
                proc.processBlock (buf, midi);
            }
            return buf.getMagnitude (0, 0, n);
        };
        proc.resetAnalyzer();
        run (60); // 6 s: past the loudness monitor's minimum
        proc.setStreamingPreview (true);
        const float expected = juce::Decibels::decibelsToGain (proc.previewGainDb()) * 0.9f;
        const float previewed = run (3);
        CHECK (proc.previewGainDb() < -5.0f && std::abs (previewed - expected) < 0.01f,
               "the preview turns a -1 dBFS sine down to the target: gain %.1f dB, peak %.3f (expected %.3f)",
               static_cast<double> (proc.previewGainDb()), static_cast<double> (previewed), static_cast<double> (expected));
        proc.setNonRealtime (true);
        CHECK (run (1) > 0.89f, "an offline render ignores the preview");
        proc.setNonRealtime (false);
        proc.setStreamingPreview (false);
        run (1);
        bool identical = true;
        run (1);
        for (int i = 0; i < n; ++i)
            identical = identical && buf.getSample (0, i) == loud[static_cast<size_t> (i)];
        CHECK (identical, "switching the preview off restores the input bit for bit");
        proc.resetAnalyzer();
        run (1);

        themis::EqMove cut;
        cut.kind = themis::EqMove::Kind::lowCut;
        cut.place = themis::EqMove::Place::side;
        cut.freqHz = 150.0f;
        std::vector<pdsp::LinkBand> back;
        pdsp::LinkCurve curve0;
        pdsp::LinkLimiter got0;
        CHECK (pdsp::link::decode (gui::linkText ({ cut }).toStdString(), back) && back.size() == 1 && back[0].kind == pdsp::LinkBand::Kind::lowCut
                   && back[0].place == pdsp::LinkBand::Place::side && std::abs (back[0].freq - 150.0) < 0.5,
               "a copied side low cut reads back as one");
        // A narrow ring's cut (the bell the plan hands over for a ring) reads back as one narrow bell at the ring.
        themis::EqMove ring;
        ring.kind = themis::EqMove::Kind::bell;
        ring.freqHz = 3226.0f;
        ring.gainDb = -4.0f;
        ring.q = static_cast<float> (themis::resonance::kCutQ);
        CHECK (pdsp::link::decode (gui::linkText ({ ring }).toStdString(), back) && back.size() == 1 && back[0].kind == pdsp::LinkBand::Kind::bell
                   && back[0].place == pdsp::LinkBand::Place::stereo && std::abs (back[0].freq - 3226.0) < 0.5 && std::abs (back[0].gainDb + 4.0) < 0.05
                   && std::abs (back[0].q - themis::resonance::kCutQ) < 0.05,
               "a copied narrow ring cut reads back as one bell");
        // A key from a newer writer is ignored whatever its value, so the band still arrives (the format's promise).
        CHECK (pdsp::link::decode ("pantheon-bands 1\nbell freq=270 gain=-2.0 q=0.70 place=mid shape=tilt\nbell freq=500 gain=1 q=1", back)
                   && back.size() == 2 && std::abs (back[0].freq - 270.0) < 0.5 && back[0].place == pdsp::LinkBand::Place::mid,
               "an unknown key with a non-numeric value does not drop the band");
        CHECK (pdsp::link::decode ("pantheon-bands 1\nbell freq=abc gain=1 q=1", back) && back.empty(),
               "a known key with a bad number still drops the band");
        // Text around the data: a byte order mark, leading spaces and a trailing tab do not reject the paste.
        CHECK (pdsp::link::decode ("\xEF\xBB\xBF  pantheon-bands 1\t\r\n  bell freq=270 gain=-2.0 q=0.70 place=mid\t\n\t\n", back) && back.size() == 1 && std::abs (back[0].freq - 270.0) < 0.5,
               "a leading BOM and space, a trailing tab and a blank line are ignored");
        CHECK (pdsp::link::decode ("pantheon-bands 1\nbell freq=1e9 gain=1e9 q=1e-300", back) && back.size() == 1 && back[0].freq == pdsp::limits::kMaxFreqHz
                   && back[0].gainDb == pdsp::limits::kMaxGainDb && back[0].q == pdsp::limits::kMinQ,
               "a frequency, gain and q outside the ranges are clamped into them");
        CHECK (pdsp::link::decode ("pantheon-bands 1\nfill lo=1 hi=1e9\nhighcut freq=5 slope=1e6", back) && back.size() == 2 && back[0].loHz == pdsp::limits::kMinFreqHz
                   && back[0].hiHz == pdsp::limits::kMaxFreqHz && back[1].freq == pdsp::limits::kMinFreqHz && back[1].slopeDbPerOct == pdsp::limits::kMaxSlopeDbPerOct,
               "a fill band's edges and a cut's corner and slope are clamped too");
        CHECK (pdsp::link::decode ("pantheon-bands 1\ncurve f0=20 oct=1e-300 db=0,1,2", back, &curve0) && !curve0.valid(), "a curve with an absurd grid is dropped");
        CHECK (pdsp::link::decodeLimiter ("  pantheon-bands 1 \n limiter ceiling=-1.0\t", got0) && got0.hasCeiling, "the limiter reader trims white space too");
        // Copy EQ hands the target curve over with its bands (Iris and Apollo draw it as their reference); a reader without curves still gets the bands.
        const auto target = proc.activeTarget();
        pdsp::LinkCurve curve;
        CHECK (pdsp::link::decode (gui::linkText ({ cut }, &target).toStdString(), back, &curve) && back.size() == 1 && curve.valid()
                   && curve.db.size() == static_cast<size_t> (themis::BandGrid::kNum) && curve.name == target.name,
               "a copied target curve travels with the bands");
        bool curveOk = true;
        for (size_t i = 0; i < curve.db.size(); ++i)
            curveOk = curveOk && std::abs (curve.db[i] - static_cast<double> (target.medianDb[i])) < 0.06;
        CHECK (curveOk && std::abs (curve.frequency (10) - themis::BandGrid::centreHz (10)) < 1.0e-6, "... point for point, on the analysis grid");
        CHECK (pdsp::link::decode (gui::linkText ({ cut }, &target).toStdString(), back) && back.size() == 1, "... and a reader without curves skips it");
        // A limiter setting (the ceiling to set, the gain to move) travels as its own line: a limiter reads it, an equaliser's reader skips it.
        themis::LimiterMove move;
        move.setsCeiling = true;
        move.ceilingDb = -1.0f;
        move.changesGain = true;
        move.gainChangeDb = -3.2f;
        pdsp::LinkLimiter got;
        const auto text = gui::linkText ({}, nullptr, move).toStdString();
        CHECK (pdsp::link::decodeLimiter (text, got) && got.hasCeiling && std::abs (got.ceilingDb + 1.0) < 0.01 && got.hasGainChange && std::abs (got.gainChangeDb + 3.2) < 0.01,
               "a copied limiter setting reads back: the ceiling and the gain change");
        CHECK (pdsp::link::decode (text, back) && back.empty() && gui::linkDestination ({}, move) == "Aegis", "... an equaliser's reader sees no band in it, and the destination is Aegis");
        CHECK (! pdsp::link::decodeLimiter (gui::linkText ({ cut }).toStdString(), got), "a band list holds no limiter setting");
        // A width line (the side width per band, from a width item) travels with the bands: a width reader gets it, `decode` skips it.
        // The mild and the strong table, set only for the bands the range covers: LOW-MID (120 Hz to 1 kHz) covers bass, low-mid and mid.
        const auto strong = themis::master::widthOver (1, 9.0, 3.0), mild = themis::master::widthOver (3, 6.0, 6.0);
        CHECK (strong.active() && ! strong.percent[0].has_value() && *strong.percent[1] == 0.0 && *strong.percent[2] == 60.0 && *strong.percent[3] == 80.0
                   && ! strong.percent[4].has_value() && ! strong.percent[5].has_value(),
               "a width item over LOW-MID with a strong mono loss sets bass 0, low-mid 60 and mid 80 %, and nothing it does not cover");
        CHECK (mild.active() && *mild.percent[5] == 100.0 && ! mild.percent[4].has_value() && ! mild.percent[1].has_value(),
               "a width item over HIGH (6 kHz up) with a mild loss sets only the high band, at its mild value");
        CHECK (*themis::master::widthOver (1, 3.5, 3.0).percent[2] == 90.0, "a loss only a little over its limit takes the mild table (low-mid 90 %)");
        CHECK (! themis::WidthMove {}.active(), "an empty width move is not active");
        const auto withWidth = gui::linkText ({ cut }, nullptr, {}, strong).toStdString();
        pdsp::LinkWidth wideBack;
        CHECK (pdsp::link::decodeWidth (withWidth, wideBack) && wideBack.percent[1].has_value() && *wideBack.percent[1] == 0.0 && *wideBack.percent[2] == 60.0
                   && ! wideBack.percent[0].has_value(),
               "the width line reads back, key by key, with the bands it does not name left absent");
        CHECK (pdsp::link::decode (withWidth, back) && back.size() == 1 && back[0].kind == pdsp::LinkBand::Kind::lowCut,
               "a band reader skips the width line and keeps the band");
        CHECK (! pdsp::link::decodeWidth (gui::linkText ({ cut }).toStdString(), wideBack) && ! pdsp::link::decodeWidth (text, wideBack),
               "a copy with no width item carries no width line (the old form)");
        CHECK (gui::linkText ({ cut }).toStdString().find("amount") == std::string::npos, "Themis writes no amount key: amount=1 is the default and is not written");
        CHECK (gui::linkDestination ({ cut }) == "Iris or Apollo", "equaliser bands go to Iris or Apollo (both read them, and Copy EQ's curve)");
        CHECK (gui::linkDestination ({}, {}, strong) == "Castor" && gui::linkDestination ({ cut }, {}, strong) == "Iris or Apollo and Castor (width)",
               "a width line is pasted in Castor, and the destination names it after the bands it comes with");
    }

    std::printf ("[1b] stereo scope: correlation follows the channel coherence, level does not matter\n");
    {
        const auto& scope = proc.stereoScope();
        runAudio (proc, 3.0, fs, 512, 0.5f, 1, 0.0f);
        CHECK (scope.hasData());
        std::printf("    independent channels: correlation %.2f\n", scope.correlation());
        CHECK (std::abs (scope.correlation()) < 0.25f);
        runAudio (proc, 3.0, fs, 512, 0.5f, 1, 1.0f);
        CHECK (scope.correlation() > 0.99f);
        runAudio (proc, 3.0, fs, 512, 0.0005f, 1, 1.0f); // 60 dB quieter
        CHECK (scope.correlation() > 0.99f);
        float l[64], r[64];
        CHECK (scope.copyRecent (l, r, 64) == 64);
        CHECK (std::abs (l[63] - r[63]) < 1.0e-6f);
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }

    std::printf ("[1c] mono fold + device preview: reads the analysis, nothing touches the audio\n");
    {
        themis::BandArray fold {};
        const auto at = [&] (double hz) { return fold[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (hz)))]; };
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        CHECK (!proc.readMonoFold (fold), "reset should clear the mono fold");

        runAudio (proc, 8.0, fs, 512, 0.5f, 1, 0.0f);
        settle();
        CHECK (proc.readMonoFold (fold));
        std::printf ("    independent channels: mono fold %.2f dB @100, %.2f dB @4k\n", at (100), at (4000));
        CHECK (std::abs (at (100) + 3.0f) < 1.5f && std::abs (at (4000) + 3.0f) < 1.5f);

        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle(); // the reset is applied by the worker; audio pushed before that would be discarded
        runAudio (proc, 8.0, fs, 512, 0.5f, 1, 1.0f);
        settle();
        CHECK (proc.readMonoFold (fold));
        CHECK (std::abs (at (100)) < 0.5f && std::abs (at (4000)) < 0.5f);

        auto* dev = proc.apvts.getParameter (params::device);
        CHECK (proc.activeDevice() == nullptr, "Translate to starts at Off"); // the default
        dev->setValueNotifyingHost (dev->convertTo0to1 (1.0f));
        CHECK (proc.activeDevice() != nullptr && proc.activeDevice()->name == "Phone speaker");
        dev->setValueNotifyingHost (dev->convertTo0to1 (0.0f));
        CHECK (proc.activeDevice() == nullptr);
        dev->setValueNotifyingHost (dev->convertTo0to1 (static_cast<float> (params::deviceNames().size() - 1)));
        CHECK (proc.activeDevice() == &themis::DeviceProfile::builtIns().back());
        dev->setValueNotifyingHost (dev->convertTo0to1 (1.0f));
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }

    std::printf ("[1d] phase check + history: a polarity flip is caught without any mid signal, and the graphs get frames\n");
    {
        themis::PhaseBands ph {};
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        CHECK (!proc.readPhase (ph), "reset should clear the phase data");
        CHECK (proc.frameHistory().sequence() <= 2, "reset should clear the history");

        const auto l = pinkNoise (static_cast<size_t> (10.0 * fs), 1, 0.5f);
        auto inverted = l;
        for (auto& x : inverted)
            x = -x;
        runBlocks (proc, l.data(), inverted.data(), l.size(), 512);
        settle();
        CHECK (proc.readPhase (ph));
        const auto report = themis::analysePhase (ph);
        std::printf ("    inverted pink noise: cause %d, level %d, %d bands flagged\n", static_cast<int> (report.cause),
                     static_cast<int> (report.level), report.flaggedBands);
        CHECK (report.cause == themis::PhaseCause::polarity && report.level == themis::Level::bad);

        themis::FrameStats frames[16];
        const int n = proc.frameHistory().copyRecent (frames, 16);
        CHECK (n == 16, "history should hold the analysed frames, got %d", n);
        CHECK (n > 0 && frames[n - 1].energy (themis::Signal::stereo, 1) > -40.0f && frames[n - 1].energy (themis::Signal::stereo, 1) < 0.0f, "low-mid energy %.1f dB", n > 0 ? frames[n - 1].energy (themis::Signal::stereo, 1) : 0.0f);
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }

    std::printf ("[1e] clipping: clean audio reads clean, a hard clipper is found, reset clears it\n");
    {
        proc.resetAnalyzer();
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
        themis::ClipTotals totals;
        runAudio (proc, 3.0, fs, 512, 0.2f, 1);
        settle();
        CHECK (proc.readClip (totals), "the clip meter should have data after audio");
        std::printf ("    clean pink noise: sample peak %.1f dBFS, true peak %.1f dBTP, %llu clips, %llu overs\n", totals.samplePeakDb, totals.truePeakDb,
                     static_cast<unsigned long long> (totals.clipEvents), static_cast<unsigned long long> (totals.overSamples));
        CHECK (totals.clipEvents == 0 && totals.overSamples == 0 && totals.truePeakDb >= totals.samplePeakDb);
        CHECK (themis::history::clip::level (totals.truePeakDb, totals.clipEvents, totals.overSamples) != themis::Level::bad);

        std::vector<float> hot (static_cast<size_t> (3.0 * fs));
        for (size_t i = 0; i < hot.size(); ++i)
            hot[i] = std::clamp (1.6f * static_cast<float> (std::sin (2.0 * juce::MathConstants<double>::pi * 220.0 * static_cast<double> (i) / fs)), -0.95f, 0.95f);
        runBlocks (proc, hot.data(), hot.data(), hot.size(), 512);
        settle();
        CHECK (proc.readClip (totals));
        std::printf ("    clipped 220 Hz tone: sample peak %.2f dBFS, %llu clips\n", totals.samplePeakDb, static_cast<unsigned long long> (totals.clipEvents));
        CHECK (totals.clipEvents > 500 && std::abs (totals.samplePeakDb + 0.45f) < 0.05f);
        CHECK (themis::history::clip::level (totals.truePeakDb, totals.clipEvents, totals.overSamples) == themis::Level::bad);
        const auto frames = recentFrames (proc);
        CHECK (std::any_of (frames.begin(), frames.end(), [] (const themis::FrameStats& f) { return f.clipped(); }), "the history should flag the clipped frames");

        proc.resetAnalyzer();
        CHECK (!proc.readClip (totals), "reset should clear the clip totals");
        runAudio (proc, 0.1, fs, 512, 0.5f, 1);
        settle();
    }

    std::printf ("[2] averaging parameter reaches the analyser setting\n");
    {
        auto* p = proc.apvts.getParameter (params::avgTime);
        p->setValueNotifyingHost (p->convertTo0to1 (3.0f));
        CHECK (proc.paramReader.averagingSeconds() == 0.0f);
        p->setValueNotifyingHost (p->convertTo0to1 (0.0f));
        CHECK (proc.paramReader.averagingSeconds() == 10.0f);
    }

    std::printf ("[4] state round trip incl. custom curve\n");
    {
        themis::TargetCurve c = themis::TargetCurve::builtIns()[2];
        c.name = "RoundTrip";
        proc.setCustomCurve (c, true);
        proc.apvts.getParameter (params::tolerance)->setValueNotifyingHost (proc.apvts.getParameter (params::tolerance)->convertTo0to1 (1.5f));
        juce::MemoryBlock blob;
        proc.getStateInformation (blob);

        ThemisProcessor other;
        other.setPlayConfigDetails (2, 2, fs, 512);
        other.prepareToPlay (fs, 512);
        other.setStateInformation (blob.getData(), static_cast<int> (blob.getSize()));
        CHECK (std::abs (other.paramReader.value (params::tolerance) - 1.5f) < 0.01f);
        CHECK (other.hasCustomCurve());
        CHECK (other.activeTarget().name == "RoundTrip");
        CHECK (std::abs (other.activeTarget().medianDb[10] - c.medianDb[10]) < 0.01f);
    }

    std::printf ("[5] learn a target from an audio file\n");
    {
        const auto wav = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("themis_smoke_pink.wav");
        wav.deleteFile();
        {
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> out (wav.createOutputStream());
            const auto options = juce::AudioFormatWriterOptions().withSampleRate (44100.0).withNumChannels (2).withBitsPerSample (16);
            auto w = fmt.createWriterFor (out, options); // takes the stream on success
            if (w != nullptr)
            {
                const auto l = pinkNoise (44100 * 14, 5, 0.5f), r = pinkNoise (44100 * 14, 6, 0.5f);
                const float* chans[] = { l.data(), r.data() };
                w->writeFromFloatArrays (chans, 2, static_cast<int> (l.size()));
            }
        }
        CHECK (wav.existsAsFile());
        bool done = false;
        juce::String error = "not called";
        proc.learnFromFiles ({ wav }, [&] (const juce::String& e) {
            error = e;
            done = true;
        });
        for (int i = 0; i < 400 && !done; ++i)
            pump (50);
        CHECK (done, "callback never fired");
        CHECK (error.isEmpty(), "%s", error.toRawUTF8());
        const auto t = proc.activeTarget();
        std::printf ("    learned \"%s\"; median @1k = %.2f dB, @100 = %.2f dB, @8k = %.2f dB\n", t.name.c_str(),
                     t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (1000)))],
                     t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (100)))],
                     t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (8000)))]);
        CHECK (t.name == "themis_smoke_pink");
        CHECK (std::abs (t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (1000)))]) < 1.5f);
        CHECK (std::abs (t.medianDb[static_cast<size_t> (std::lround (themis::BandGrid::indexForHz (8000)))]) < 1.5f);
        wav.deleteFile();

        proc.learnFromFiles ({ juce::File ("/nonexistent/nothing.wav") }, [&] (const juce::String& e) {
            error = e;
            done = true;
        });
        done = false;
        for (int i = 0; i < 100 && !done; ++i)
            pump (50);
        CHECK (done && error.isNotEmpty(), "bad file should report an error");
    }

    std::printf ("[5b] reference player: a rate change stops it at once and decodes it again; going down is low-passed first\n");
    {
        const auto writeTone = [] (const juce::File& file, double rate, double hz) {
            file.deleteFile();
            juce::WavAudioFormat fmt;
            std::unique_ptr<juce::OutputStream> out (file.createOutputStream());
            const auto options = juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (2).withBitsPerSample (24);
            if (auto w = fmt.createWriterFor (out, options))
            {
                std::vector<float> v (static_cast<size_t> (rate * 4.0));
                for (size_t i = 0; i < v.size(); ++i)
                    v[i] = static_cast<float> (0.3 * std::sin (2.0 * juce::MathConstants<double>::pi * hz * static_cast<double> (i) / rate));
                const float* chans[] = { v.data(), v.data() };
                w->writeFromFloatArrays (chans, 2, static_cast<int> (v.size()));
            }
        };
        const auto temp = juce::File::getSpecialLocation (juce::File::tempDirectory);
        const auto wav = temp.getChildFile ("themis_smoke_ref96.wav"), ultra = temp.getChildFile ("themis_smoke_ultra96.wav");
        writeTone (wav, 96000.0, 1000.0);
        writeTone (ultra, 96000.0, 30000.0);

        ThemisProcessor refProc;
        refProc.setRateAndBufferSizeDetails (fs, 512); // a host does this before prepareToPlay; getSampleRate() reads it
        refProc.prepareToPlay (fs, 512);
        const auto load = [&] (const juce::File& f) {
            bool done = false;
            juce::String error = "not called";
            refProc.loadReference (f, [&] (const juce::String& e) { error = e; done = true; });
            for (int i = 0; i < 400 && !done; ++i)
                pump (50);
            return error;
        };
        const auto ultraError = load (ultra);
        CHECK (ultraError.isNotEmpty() || refProc.referenceLufs() < -40.0f, "a 30 kHz tone at 96 kHz must not fold back into the band when decoded for 48 kHz (unfiltered it reads about -13 LUFS, read %.1f)",
               static_cast<double> (refProc.referenceLufs()));
        const auto error = load (wav);
        CHECK (error.isEmpty() && refProc.hasReference(), "%s", error.toRawUTF8());
        CHECK (refProc.referenceLufs() > -20.0f && refProc.referenceLufs() < -10.0f, "a 0.3 sine reads about -13 LUFS, read %.1f", static_cast<double>(refProc.referenceLufs()));
        refProc.setReferenceOn (true);
        CHECK (refProc.referenceOn(), "the reference switches on");
        refProc.setRateAndBufferSizeDetails (44100.0, 512);
        refProc.prepareToPlay (44100.0, 512);
        CHECK (!refProc.referenceOn(), "a new sample rate stops the reference at once, with no editor timer to do it");
        refProc.setReferenceOn (true);
        CHECK (!refProc.referenceOn(), "... and it cannot be switched on until it is decoded for the new rate");
        for (int i = 0; i < 400 && !(refProc.setReferenceOn (true), refProc.referenceOn()); ++i)
            pump (50);
        CHECK (refProc.referenceOn(), "... which the processor does by itself");
        refProc.setReferenceOn (false);
        wav.deleteFile();

        // The file has gone when the rate changes: the reference is off and says why, and it plays again at the rate it was decoded for.
        refProc.setRateAndBufferSizeDetails (fs, 512);
        refProc.prepareToPlay (fs, 512);
        for (int i = 0; i < 100 && refProc.whyReferenceIsOff().isEmpty(); ++i)
            pump (50);
        refProc.setReferenceOn (true);
        CHECK (refProc.whyReferenceIsOff().isNotEmpty() && !refProc.referenceOn(), "a reference that cannot be decoded for the new rate says so");
        {
            AuditionPanel panel (refProc);
            CHECK (panel.compareText().contains ("Can't play " + refProc.referenceName()), "the panel names the reference it can't play");
            juce::TextButton* ref = nullptr;
            for (auto* c : panel.getChildren())
                if (auto* b = dynamic_cast<juce::TextButton*> (c); b != nullptr && b->getButtonText() == "REF")
                    ref = b;
            CHECK (ref != nullptr && !ref->isEnabled() && ref->getTooltip().contains (refProc.whyReferenceIsOff().trimCharactersAtEnd (".")), "... and REF is off and says why");
        }
        // Tried once for each rate: with the file back, only another rate tries again.
        writeTone (wav, 96000.0, 1000.0);
        for (int i = 0; i < 10; ++i)
        {
            refProc.updateListen(); // as the editor's timer does
            pump (50);
        }
        CHECK (refProc.whyReferenceIsOff().isNotEmpty(), "a rate that failed is not tried again by the timer");
        refProc.setRateAndBufferSizeDetails (88200.0, 512);
        refProc.prepareToPlay (88200.0, 512);
        for (int i = 0; i < 400 && !(refProc.setReferenceOn (true), refProc.referenceOn()); ++i)
        {
            refProc.updateListen();
            pump (50);
        }
        CHECK (refProc.referenceOn() && refProc.whyReferenceIsOff().isEmpty(), "... and another rate is");
        refProc.setReferenceOn (false);
        refProc.setRateAndBufferSizeDetails (44100.0, 512);
        refProc.prepareToPlay (44100.0, 512);
        for (int i = 0; i < 400 && !(refProc.setReferenceOn (true), refProc.referenceOn()); ++i)
            pump (50);
        wav.deleteFile();
        refProc.setRateAndBufferSizeDetails (fs, 512); // and gone again, for the way back
        refProc.prepareToPlay (fs, 512);
        for (int i = 0; i < 100 && refProc.whyReferenceIsOff().isEmpty(); ++i)
            pump (50);
        refProc.setRateAndBufferSizeDetails (44100.0, 512);
        refProc.prepareToPlay (44100.0, 512);
        pump (100);
        refProc.setReferenceOn (true);
        CHECK (refProc.whyReferenceIsOff().isEmpty() && refProc.referenceOn(), "... and back at the rate it was decoded for it plays again");

        // Removed: off, unnamed, its memory gone once a block has passed, and a decode that was under way does not bring it back.
        {
            AuditionPanel panel (refProc);
            juce::AudioBuffer<float> block (2, 512);
            juce::MidiBuffer none;
            block.clear();
            refProc.processBlock (block, none);
            refProc.updateListen();
            CHECK (!refProc.holdsRetiredReference(), "(no older clip is waiting)");
            panel.removeReference();
            CHECK (!refProc.hasReference() && !refProc.referenceOn() && refProc.referenceName().isEmpty() && refProc.whyReferenceIsOff().isEmpty() && panel.compareText().endsWith ("--"),
                   "the reference is removed, and the panel says so");
            CHECK (refProc.holdsRetiredReference(), "its memory waits for the audio thread");
            for (int i = 0; i < 2; ++i) // the first takes it off the audio thread, after the next it is freed
            {
                refProc.processBlock (block, none);
                refProc.updateListen();
            }
            CHECK (!refProc.holdsRetiredReference(), "... and is freed after the next blocks");
            writeTone (wav, 96000.0, 1000.0);
            bool answered = false;
            refProc.loadReference (wav, [&] (const juce::String&) { answered = true; });
            refProc.clearReference();
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && !refProc.hasReference(), "a file that was being read when the reference was removed is not taken");
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "another can be loaded after it");

            // Another session opens in this instance: it does not get the reference, nor a curve that was being learned for the one before.
            juce::MemoryBlock session;
            refProc.getStateInformation (session);
            refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize()));
            CHECK (!refProc.hasReference() && refProc.referenceName().isEmpty() && panel.compareText().endsWith ("--"), "a loaded session does not keep the reference of the one before it");
            answered = false;
            refProc.loadReference (wav, [&] (const juce::String&) { answered = true; });
            refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize()));
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && !refProc.hasReference(), "... nor one that was still being read");
            juce::String learned;
            answered = false;
            const int curves = refProc.curveChanges();
            refProc.learnFromFiles ({ wav }, [&] (const juce::String& e) { learned = e; answered = true; });
            refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize()));
            const int loadedCurves = refProc.curveChanges();
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && learned.contains ("Another session") && loadedCurves == curves + 1 && refProc.curveChanges() == loadedCurves && !refProc.isLearning(),
                   "a LEARN that ends after a session was loaded leaves that session's curve alone, and says so");
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "(loaded again)");
            const auto loadOffThread = [&] { std::thread ([&] { refProc.setStateInformation (session.getData(), static_cast<int> (session.getSize())); }).join(); pump (50); };
            loadOffThread();
            CHECK (!refProc.hasReference(), "a session the host loads on another thread does not keep it either");
            answered = false;
            refProc.loadReference (wav, [&] (const juce::String&) { answered = true; });
            loadOffThread();
            for (int i = 0; i < 400 && !answered; ++i)
                pump (50);
            CHECK (answered && !refProc.hasReference(), "... nor one that was still being read");
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "(loaded once more)");

            // Removed while it is heard, turned down to a quiet master: it fades out from there, neither cut off nor louder on its way.
            for (int i = 0, at = 0; i < 400; ++i) // past the 3 s the loudness needs
            {
                for (int k = 0; k < 512; ++k, ++at)
                    for (int ch = 0; ch < 2; ++ch)
                        block.setSample (ch, k, 0.03f * static_cast<float> (std::sin (0.14 * at)));
                refProc.processBlock (block, none);
                if (i % 20 == 0)
                    pump (5);
            }
            refProc.updateListen();
            refProc.setReferenceOn (true);
            for (int i = 0; i < 4; ++i)
            {
                block.clear();
                refProc.processBlock (block, none);
            }
            const float playing = block.getRMSLevel (0, 0, 512), loudest = block.getMagnitude (0, 512);
            CHECK (loudest < 0.1f, "(the reference is turned down: 0.3 is heard as %.3f)", static_cast<double> (loudest));
            refProc.clearReference();
            block.clear();
            refProc.processBlock (block, none);
            CHECK (block.getMagnitude (0, 512) <= loudest * 1.02f, "a removed reference never gets louder: %.3f, then %.3f", static_cast<double> (loudest), static_cast<double> (block.getMagnitude (0, 512)));
            CHECK (playing > 0.01f && block.getRMSLevel (0, 0, 100) > 0.5f * playing && block.getSample (0, 511) == 0.0f, "a removed reference fades out: %.3f playing, %.3f at the start of the next block",
                   static_cast<double> (playing), static_cast<double> (block.getRMSLevel (0, 0, 100)));

            // Removed while it is decoded again for a new rate: it stays away, and another can be chosen at once.
            CHECK (load (wav).isEmpty(), "(loaded)");
            refProc.setRateAndBufferSizeDetails (fs, 512);
            refProc.prepareToPlay (fs, 512);
            refProc.updateListen(); // starts the decode
            refProc.clearReference();
            CHECK (load (wav).isEmpty() && refProc.hasReference(), "another file is taken while the old one is still being read");
            refProc.clearReference();
            pump (500);
            CHECK (!refProc.hasReference(), "... and the removed one does not come back");
            wav.deleteFile();
        }
        refProc.setReferenceOn (false);
        ultra.deleteFile();
    }

    std::printf ("[5b2] a restart by the host starts the event log over, with the meters\n");
    {
        ThemisProcessor p;
        p.setRateAndBufferSizeDetails (fs, 512);
        p.prepareToPlay (fs, 512);
        const auto l = pinkNoise (static_cast<size_t> (fs * 4.0), 41, 8.0f); // far over full scale
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        for (size_t at = 0; at + 512 <= l.size() && p.eventLogCopy().entries().empty(); at += 512)
        {
            buf.copyFrom (0, 0, l.data() + at, 512);
            buf.copyFrom (1, 0, l.data() + at, 512);
            p.processBlock (buf, midi);
            juce::Thread::sleep (2);
        }
        CHECK (!p.eventLogCopy().entries().empty(), "(something is logged)");
        p.releaseResources();
        p.prepareToPlay (fs, 512);
        CHECK (p.eventLogCopy().entries().empty(), "after a restart the log is empty");
    }

    std::printf ("[5c] auto reset: a start from the beginning of the timeline restarts the measurement (when it is on)\n");
    {
        struct TestPlayHead : juce::AudioPlayHead
        {
            bool playing = false;
            juce::int64 samples = 0;
            juce::Optional<PositionInfo> getPosition() const override
            {
                PositionInfo info;
                info.setIsPlaying (playing);
                info.setTimeInSamples (samples);
                return info;
            }
        };
        ThemisProcessor p2;
        p2.setRateAndBufferSizeDetails (fs, 512);
        p2.prepareToPlay (fs, 512);
        TestPlayHead head;
        p2.setPlayHead (&head);
        const auto l = pinkNoise (static_cast<size_t> (fs * 25.0), 31, 0.2f), r = pinkNoise (static_cast<size_t> (fs * 25.0), 32, 0.2f);
        juce::AudioBuffer<float> buf (2, 512);
        juce::MidiBuffer midi;
        // Plays `seconds` from the head's position, the way a host would: block after block, the position advancing.
        const auto play = [&] (double seconds) {
            const int blocks = static_cast<int> (seconds * fs / 512.0);
            for (int b = 0; b < blocks; ++b)
            {
                const auto at = static_cast<size_t> (head.samples) % (l.size() - 512);
                buf.copyFrom (0, 0, l.data() + at, 512);
                buf.copyFrom (1, 0, r.data() + at, 512);
                head.playing = true;
                p2.processBlock (buf, midi);
                head.samples += 512;
            }
            head.playing = false; // the host stops
            p2.processBlock (buf, midi);
        };
        const auto measured = [&] { return p2.loudnessMonitor().seconds(); };

        CHECK (p2.paramReader.resetsOnPlay(), "on by default");
        play (22.0);
        CHECK (measured() > 20.0, "22 s played, read %.1f", measured());
        head.samples = 0;
        play (0.1); // starts from the beginning again: measured afresh
        CHECK (measured() < 1.0, "on by default: starting from the beginning measures afresh, read %.1f", measured());

        if (auto* parameter = p2.apvts.getParameter (params::resetOnPlay))
            parameter->setValueNotifyingHost (0.0f);
        CHECK (!p2.paramReader.resetsOnPlay());
        play (22.0);
        head.samples = 0;
        play (0.1); // the setting is off: the measurement keeps running
        CHECK (measured() > 20.0, "off: starting from the beginning keeps the measurement, read %.1f", measured());
        if (auto* parameter = p2.apvts.getParameter (params::resetOnPlay))
            parameter->setValueNotifyingHost (1.0f);
        CHECK (p2.paramReader.resetsOnPlay());
        head.samples = 4 * 512 * 100; // part-way into the song
        play (0.1);
        CHECK (measured() > 20.0, "on: starting part-way in does not reset, read %.1f", measured());
        head.samples = 0;
        play (3.0);
        CHECK (measured() > 2.5 && measured() < 4.0, "on: a start from the beginning measured afresh (3 s played), read %.1f", measured());
        p2.setPlayHead (nullptr);

        // A session saved before the setting existed has no stored value for it: it opens with the old default (off).
        {
            auto state = p2.apvts.copyState();
            for (int i = state.getNumChildren() - 1; i >= 0; --i)
                if (state.getChild (i).getProperty ("id").toString() == params::resetOnPlay)
                    state.removeChild (i, nullptr);
            juce::MemoryBlock block;
            juce::AudioProcessor::copyXmlToBinary (*state.createXml(), block);
            ThemisProcessor older;
            older.setStateInformation (block.getData(), static_cast<int> (block.getSize()));
            CHECK (!older.paramReader.resetsOnPlay(), "a session without the setting opens with auto reset off");
            CHECK (older.apvts.getParameter (params::resetOnPlay) != nullptr);
        }
    }

    std::printf ("[5d] held curve, true-peak ceiling and the added loudness targets\n");
    {
        ThemisProcessor p3;
        p3.setRateAndBufferSizeDetails (fs, 512);
        p3.prepareToPlay (fs, 512);
        CHECK (!p3.holdCurve() && !p3.hasHeldCurve(), "nothing to hold before anything is measured");
        runAudio (p3, 8.0, fs, 512, 0.2f, 41);
        settle();
        themis::BandArray live {}, held {};
        CHECK (p3.readSpectrum (live) && p3.holdCurve() && p3.hasHeldCurve() && p3.readHeldCurve (held) && held == live, "the held curve is the live one at that moment");
        runAudio (p3, 8.0, fs, 512, 0.2f, 42, 0.9f); // a different image: the live curve moves, the held one does not
        settle();
        themis::BandArray after {}, heldAfter {};
        CHECK (p3.readSpectrum (after) && p3.readHeldCurve (heldAfter) && heldAfter == held, "the held curve does not follow the live one");
        p3.releaseHeldCurve();
        CHECK (!p3.hasHeldCurve());

        CHECK (std::abs (p3.paramReader.truePeakCeilingDb() + 1.0f) < 1.0e-6f, "the ceiling defaults to the old -1 dBTP");
        if (auto* parameter = p3.apvts.getParameter (params::truePeakCeiling))
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (-3.0f));
        CHECK (std::abs (p3.masterInputs().truePeakCeilingDb + 3.0f) < 1.0e-4f, "the plan reads the ceiling the user set");
        CHECK (params::kNumLoudnessTargets == 5 && params::loudnessTargets[3].lufs == -16.0f && params::loudnessTargets[4].lufs == -23.0f, "-16 and -23 LUFS are appended");
        if (auto* parameter = p3.apvts.getParameter (params::loudnessTarget))
        {
            parameter->setValueNotifyingHost (parameter->convertTo0to1 (4.0f));
            CHECK (std::abs (p3.masterInputs().targetLufs + 23.0f) < 1.0e-4f && p3.masterInputs().deliveryName == "broadcast", "the broadcast target reaches the plan");
        }
        p3.releaseResources();
    }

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

    proc.releaseResources();
    std::printf ("\n%d checks, %d failures\n", checks, failures);
    return failures == 0 ? 0 : 1;
}
