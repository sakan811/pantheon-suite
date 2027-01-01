// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Session: the monitor chain (headphones, playback only) and its file.

#include "../Session.h"

namespace olympus
{
bool Session::addMonitorPlugin (const juce::String& query, int position, juce::String& error)
{
    const auto exact = catalog.resolve (query, error);
    if (exact.isEmpty()) return false;
    auto slot = makeSlot (exact, nullptr, error, 0.0, false);
    if (slot == nullptr) return false;
    const juce::ScopedLock sl (lock);
    position = position < 0 || position > (int) monitor.size() ? (int) monitor.size() : position;
    ensureSlotDryScratch (*slot);
    monitor.insert (monitor.begin() + position, std::move (slot));
    bumpRevision();
    return true;
}

bool Session::removeMonitorPlugin (int index, juce::String& error)
{
    std::unique_ptr<Slot> gone;   // before the lock, so it is destroyed after it
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) monitor.size())) { error = "No monitor plugin " + juce::String (index); return false; }
    if (monitor[(size_t) index]->instance != nullptr) monitor[(size_t) index]->instance->setPlayHead (nullptr);
    gone = std::move (monitor[(size_t) index]);
    monitor.erase (monitor.begin() + index);
    bumpRevision();
    return true;
}

Slot* Session::monitorSlotAt (int index, juce::String& error) const
{
    if (! juce::isPositiveAndBelow (index, (int) monitor.size())) { error = "No monitor plugin " + juce::String (index); return nullptr; }
    return monitor[(size_t) index].get();
}

bool Session::moveMonitorPlugin (int from, int to, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (from, (int) monitor.size()) || ! juce::isPositiveAndBelow (to, (int) monitor.size()))
    { error = "No monitor plugin " + juce::String (juce::isPositiveAndBelow (from, (int) monitor.size()) ? to : from); return false; }
    auto slot = std::move (monitor[(size_t) from]);
    monitor.erase (monitor.begin() + from);
    monitor.insert (monitor.begin() + to, std::move (slot));
    bumpRevision();
    return true;
}

bool Session::setMonitorPluginBypass (int index, bool bypass, juce::String& error)
{
    const juce::ScopedLock sl (lock);
    if (! juce::isPositiveAndBelow (index, (int) monitor.size())) { error = "No monitor plugin " + juce::String (index); return false; }
    monitor[(size_t) index]->bypass = bypass;
    ensureSlotDryScratch (*monitor[(size_t) index]);   // a bypassed plugin is not late
    bumpRevision();
    return true;
}

void Session::setMonitorBypass (bool bypass)
{
    monitorBypass = bypass;
    bumpRevision();
}

int Session::monitorLatency() const
{
    const juce::ScopedLock sl (lock);
    if (monitorBypass) return 0;
    int sum = 0;
    for (auto& s : monitor) sum += s->latency();
    return sum;
}

// Long enough that the switch is no click, short enough to compare by ear
static constexpr double kMonitorFadeSeconds = 0.010;
static constexpr double kMonitorRunInSeconds = 0.050;

void Session::processMonitor (juce::AudioBuffer<float>& out)
{
    const int n = out.getNumSamples();
    const int copied = juce::jmin (out.getNumChannels(), kMaxMonitorChannels);
    if (n <= 0 || copied <= 0)
        return;
    const float target = monitorBypass ? 0.0f : 1.0f;
    if (target <= 0.0f && monitorHeard <= 0.0f)
    {
        monitorHeard = 0.0f;
        monitorRunIn = -1;
        return;
    }
    const juce::ScopedTryLock sl (lock);
    if (! sl.isLocked())
        return;
    bool active = false;
    for (auto& s : monitor)
        active = active || (s->instance != nullptr && ! s->bypass);
    if (! active)
    {
        settleMonitor();
        return;
    }
    if (monitorHeard < 0.0f)
    {
        monitorHeard = target;   // nothing was heard to cross over from
        monitorRunIn = 0;
        if (target <= 0.0f)
            return;
    }
    const double rate = sampleRate > 0.0 ? sampleRate : 44100.0;
    if (monitorRunIn < 0)
    {
        monitorRunIn = (int) (rate * kMonitorRunInSeconds);
        for (auto& s : monitor) monitorRunIn += s->latency();
    }
    const float step = (float) (1.0 / (rate * kMonitorFadeSeconds));
    const int viewChannels = juce::jmax (2, copied);
    for (int start = 0; start < n; start += kBlockSize)
    {
        const int count = juce::jmin (kBlockSize, n - start);
        for (int ch = 0; ch < viewChannels; ++ch)
        {
            if (ch < copied) monitorScratch.copyFrom (ch, 0, out, ch, start, count);
            else monitorScratch.clear (ch, 0, count);
        }
        juce::AudioBuffer<float> view (monitorScratch.getArrayOfWritePointers(), viewChannels, count);
        midiScratch.clear();
        for (auto& s : monitor)
            processSlot (*s, view, midiScratch);
        if (target > 0.0f && monitorHeard >= 1.0f)
        {
            for (int ch = 0; ch < copied; ++ch)
                out.copyFrom (ch, start, monitorScratch, ch, 0, count);
            continue;
        }
        for (int i = 0; i < count; ++i)
        {
            if (target <= 0.0f) monitorHeard = juce::jmax (0.0f, monitorHeard - step);
            else if (monitorRunIn > 0) --monitorRunIn;
            else monitorHeard = juce::jmin (1.0f, monitorHeard + step);
            if (monitorHeard <= 0.0f)
                continue;
            for (int ch = 0; ch < copied; ++ch)
            {
                float* mix = out.getWritePointer (ch, start);
                mix[i] += monitorHeard * (monitorScratch.getSample (ch, i) - mix[i]);
            }
        }
    }
}

bool Session::saveMonitor (const juce::File& file, juce::String& error)
{
    auto xml = std::make_unique<juce::XmlElement> ("OlympusMonitor");
    xml->setAttribute ("version", kMonitorVersion);
    xml->setAttribute ("bypass", monitorBypass.load());
    {
        // every plugin's state is read here: not while processBlock runs beside it
        const juce::ScopedLock sl (lock);
        for (auto& s : monitor)
        {
            auto* e = xml->createNewChildElement ("Plugin");
            e->setAttribute ("plugin", s->plugin);
            e->setAttribute ("bypass", s->bypass);
            if (s->wet < 0.9999f)
                e->setAttribute ("wet", (double) s->wet);
            e->setAttribute ("state", stateOf (*s).toBase64Encoding());
        }
    }
    file.getParentDirectory().createDirectory();
    juce::TemporaryFile temp (file);
    if (! xml->writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
    {
        error = "Cannot write " + file.getFullPathName();
        return false;
    }
    return true;
}

bool Session::readMonitorFile (const juce::File& file, std::vector<SavedMonitorPlugin>& plugins, bool& bypassed, juce::String& error)
{
    plugins.clear();
    bypassed = false;
    if (! file.existsAsFile())
        return true;
    const auto xml = juce::parseXML (file);
    if (xml == nullptr || ! xml->hasTagName ("OlympusMonitor")) { error = file.getFileName() + " is not an Olympus monitor chain."; return false; }
    if (xml->getIntAttribute ("version", 1) > kMonitorVersion) { error = "This monitor chain is from a newer Olympus."; return false; }
    for (auto* e : xml->getChildWithTagNameIterator ("Plugin"))
    {
        SavedMonitorPlugin p;
        p.plugin = e->getStringAttribute ("plugin");
        p.bypass = e->getBoolAttribute ("bypass");
        const double rawWet = e->getDoubleAttribute ("wet", 1.0);
        p.wet = std::isfinite (rawWet) ? juce::jlimit (0.0f, 1.0f, (float) rawWet) : 1.0f;
        p.state.fromBase64Encoding (e->getStringAttribute ("state"));
        plugins.push_back (std::move (p));
    }
    bypassed = xml->getBoolAttribute ("bypass");
    return true;
}

bool Session::loadMonitor (const juce::File& file, juce::StringArray& problems)
{
    std::vector<std::unique_ptr<Slot>> fresh;   // before the lock: the old plugins go with it, after the lock
    if (! file.existsAsFile())
    {
        const juce::ScopedLock sl (lock);
        for (auto& s : monitor)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        monitor.swap (fresh);
        bumpRevision();
        return true;
    }
    std::vector<SavedMonitorPlugin> saved;
    bool bypassed = false;
    if (juce::String error; ! readMonitorFile (file, saved, bypassed, error)) { problems.add (error); return false; }

    for (const auto& p : saved)
    {
        juce::String problem;
        auto slot = makeSlot (p.plugin, &p.state, problem, 0.0, false);
        if (slot == nullptr)
        {
            problems.add ("Monitor '" + p.plugin + "': " + problem);
            slot = std::make_unique<Slot>();
            slot->plugin = p.plugin;
            slot->savedState = p.state;
        }
        slot->bypass = p.bypass;
        slot->wet = p.wet;
        ensureSlotDryScratch (*slot);
        fresh.push_back (std::move (slot));
    }
    const juce::ScopedLock sl (lock);
    for (auto& s : monitor)
        if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    monitor.swap (fresh);
    monitorBypass = bypassed;
    bumpRevision();
    return true;
}
} // namespace olympus
