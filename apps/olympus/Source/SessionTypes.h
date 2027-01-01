// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "Catalog.h"
#include "DelayLine.h"
#include "OlympusLimits.h"
#include "LiveLoudness.h"
#include "PumpedTask.h"
#include "Synth.h"
#include "Tempo.h"

#include <pantheon/dsp/Stretch.h>
#include <pantheon/dsp/Transients.h>

#include <juce_audio_formats/juce_audio_formats.h>

#if defined(__APPLE__)
#include <dispatch/dispatch.h>
#else
#include <semaphore.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <optional>
#include <set>
#include <thread>

// What a session is made of: slots, clips, notes, automation, tracks, groups, scenes, and the options and results of a render. Plain data;
// the Session that owns them, and the rules of its lock, are in Session.h.
namespace olympus
{
inline constexpr int kProjectVersion = 16; // 16: channel pressure, key pressure or a program change in a MIDI clip (a Controller's kind); 15: a mixer scene with a strip that records nothing (a Strip with only an absent attribute: a track added after the save and moved before a recorded one); 14: controllers in a MIDI clip (Controller children of a MidiClip); 13: a track's stereo width (a width attribute on a Track or a scene's Strip); 12: a muted track that keeps its pre-fader sends (a track's mutePreSends attribute); 11: post-fader plugins (a slot's postFader attribute); 10: solo-isolate or solo-safe (a track's soloIsolate and soloSafe attributes); 9: mixer scenes (a Scenes child of the project); 8: clip effects (a clip's fxOriginal and its Effect children; its file is the rendered WAV); 7: playlists (Playlist children of a Track, the alternatives of its clips); 6: time-stretched clips (stretch, pitch, stretchFast and Warp children); 5: tempo ramps, more than one meter, beat-locked clips and markers; 4: clip layers, the layered flag, the crossfade and the clip gain lines (a version 3 reader would sum them)
// A project with no ramp, one meter and no beat-locked item is written as version 4 exactly as before, so an older Olympus still opens it.
// A project with no playlist is written as the version it always was (6 when a clip is stretched), so its bytes do not change.
// A project with no clip effect is written as version 7 or lower, as before; only one with an effect is version 8.
// A project with no mixer scene is written as version 8 or lower, as before; only one with a scene is version 9.
// A project with no track isolated or solo-safe is written as version 9 or lower, as before; only one with either is version 10.
// A project with no post-fader plugin is written as version 10 or lower, as before; only one with a post-fader slot is version 11.
// A project where every mute silences the pre-fader sends is written as version 11 or lower, as before; only one with a track that keeps them is 12.
// A project whose tracks and scenes all have width 1 is written as version 12 or lower, as before; only one with another width is 13.
// A project where every scene strip is recorded is written as version 14 or lower, as before; only one with an absent strip is version 15 (a
// version 14 reader would recall such a track to 0 dB).
inline constexpr int kProjectVersionControllers = 14;
inline constexpr int kProjectVersionAbsentStrip = 15;
inline constexpr int kProjectVersionWidth = 13;
inline constexpr int kProjectVersionMute = 12;
inline constexpr int kProjectVersionPost = 11;
inline constexpr int kProjectVersionSolo = 10;
inline constexpr int kProjectVersionScenes = 9;
inline constexpr int kProjectVersionEffects = 8;
inline constexpr int kMaxScenes = 100; // the most mixer scenes a project holds
inline constexpr int kProjectVersionPlaylists = 7;
inline constexpr int kProjectVersionStretched = 6;
inline constexpr int kProjectVersionBeats = 5;
inline constexpr int kProjectVersionPlain = 4;
inline constexpr int kMonitorVersion = 1; // monitor.xml, separate from the project's version
inline constexpr int kBlockSize = 512;
inline constexpr int kMaxEffectsPerClip = 64; // the most plugins a clip's region effects take (the same limit as a track's chain)
inline constexpr int kMaxMonitorChannels = 8; // the most channels the monitor chain is handed (a device's outputs past this are not run)
inline constexpr juce::int64 kMaxSafeSample = std::numeric_limits<juce::int64>::max() / 4; // the largest timeline position: a rate change scales it without overflowing
inline constexpr double kMinValidRate = 8000.0, kMaxValidRate = 768000.0; // a saved sample rate outside these is not a rate Olympus can use

// Hears a plugin say its latency has changed (a linear-phase switch, say). A plugin may say so on any thread, so it only sets a flag: the
// window's timer reads it on the message thread and the session follows (Session::takeLatencyChange). One is owned by each Session.
class LatencyWatch : public juce::AudioProcessorListener
{
public:
    std::atomic<bool> changed { false };
    void audioProcessorParameterChanged (juce::AudioProcessor*, int, float) override {}
    void audioProcessorChanged (juce::AudioProcessor*, const ChangeDetails& details) override
    {
        if (details.latencyChanged)
            changed = true;
    }
};

// Hears a plugin parameter's gesture (its control is being held, or let go). A plugin may say so on any thread, so this only stores the
// parameter's index and whether the gesture is starting; the automation writer (AutoWrite.h) reads both on the message thread.
class ParamTouchWatch : public juce::AudioProcessorParameter::Listener
{
public:
    std::atomic<int> touchedParam { -1 };
    std::atomic<bool> touching { false };
    std::atomic<float> valueBefore { 0.0f };          // the touched parameter's value as its gesture began
    const juce::AudioProcessor* plugin = nullptr;     // whose parameters are heard: set once, before the first of them is listened to
    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int index, bool starting) override
    {
        if (starting && plugin != nullptr && juce::isPositiveAndBelow (index, plugin->getParameters().size()))
            valueBefore = plugin->getParameters()[index]->getValue();
        touchedParam = index;
        touching = starting;
    }
};

// Hears what goes into a slot and what comes out of it. Null except while a listening tool renders offline (ListenChain.h): it may allocate.
struct SlotTap
{
    virtual ~SlotTap() = default;
    virtual void input (const juce::AudioBuffer<float>&) = 0;
    virtual void output (const juce::AudioBuffer<float>&) = 0;
};

// What a batch takes out, kept until it has let go of Session::lock (Editor::runBatch). While a Scope lives, a Slot that is destroyed on this
// thread hands its plugin over, and a Track its audio, instead of freeing them there. A scope inside another leaves the outer one in charge.
struct FreeLater
{
    std::vector<std::unique_ptr<juce::AudioPluginInstance>> plugins;
    std::vector<std::shared_ptr<const juce::AudioBuffer<float>>> audio;

    static FreeLater*& current() { static thread_local FreeLater* c = nullptr; return c; }

    struct Scope
    {
        explicit Scope (FreeLater& f) : owns (current() == nullptr) { if (owns) current() = &f; }
        ~Scope() { if (owns) current() = nullptr; }
        Scope (const Scope&) = delete;
        Scope& operator= (const Scope&) = delete;
        const bool owns;
    };
};

struct Slot
{
    juce::String plugin;                                 // the plugin's name, as the catalog knows it
    bool bypass = false;
    bool postFader = false;                              // a track or bus slot that runs after the fader and pan (the chain keeps its order)
    float wet = 1.0f;                                    // 0.0 (dry) .. 1.0 (wet)
    int sidechainTrack = -1;                             // -1 = none, >= 0 = source track index for sidechain input (ch 2-3)
    // A keyed slot hears its key in time with its audio: the one that arrives first waits (Session::chainOutLatency). At most one of the two
    // has a delay; both are set by updateLatenciesLocked and used by the live path and the render.
    DelayLine keyDelay, audioDelay;
    juce::AudioBuffer<float> dryScratch;                 // sized to >= 2 x kBlockSize off the audio thread for wet/dry blending
    // The dry signal waits as long as the plugin is late, so the two are blended in time. It is fed at any wet (a wet turned down finds its dry
    // there) and emptied where the plugin itself is reset, so both hold the same moment; a new latency starts silent, and so does a slot that was
    // off (processSlot). It follows the plugin's own latency: ensureSlotDryScratch.
    DelayLine dryDelay;
    // A bypass that is switched while it plays crosses over (Session::processSlot), so it does not click: how much of the plugin is heard, 0..1,
    // and how many samples it still runs unheard after it was switched on (-1: it was off). settle(): the next block starts on or off at once.
    // Both change under Session::lock.
    static constexpr double kSwitchFadeSeconds = 0.010;    // long enough that a switch is no click, short enough to compare by ear
    static constexpr double kSwitchRunInSeconds = 0.050;   // with its latency: what is left in most plugins from before is gone (not a long tail)
    float heard = -1.0f;                                 // -1: settled
    int runIn = 0;
    juce::AudioBuffer<float> fadeScratch;                // what goes into the plugin, for the crossover (2 x kBlockSize, sized with dryScratch)
    std::unique_ptr<juce::AudioPluginInstance> instance; // null while the plugin is not installed on this machine
    juce::MemoryBlock savedState;                        // what a missing plugin had, kept so a project that is saved again does not lose it
    LatencyWatch* watch = nullptr;                       // the session's listener on `instance`, removed before the instance goes
    SlotTap* tap = nullptr;                              // set and cleared under Session::lock, around one offline render
    ParamTouchWatch touch;                               // hears the gestures of the instance's parameters (listenToParameters)
    // The parameters' names, read once when the slot is made (message thread, outside Session::lock). A plugin with thousands of parameters
    // (a sampler) takes long to name them all, and the arrangement's snapshot is rebuilt under the lock on every edit: it reads this list.
    struct ParamName { int index = 0; juce::String name; };
    std::vector<ParamName> paramNames;

    void settle() noexcept { heard = -1.0f; runIn = 0; }
    bool runs() const noexcept { return instance != nullptr && (! bypass || heard > 0.0f); }                      // on, or still fading out
    bool heardWhole() const noexcept { return instance != nullptr && ! bypass && (heard < 0.0f || heard >= 1.0f); } // on, and not fading in

    Slot() = default;
    Slot (const Slot&) = delete;
    Slot& operator= (const Slot&) = delete;
    ~Slot()
    {
        stopListeningToParameters(); // while the instance still exists: its parameters hold the listener's pointer
        if (instance != nullptr && watch != nullptr) instance->removeListener (watch);
        if (auto* later = FreeLater::current(); later != nullptr && instance != nullptr) later->plugins.push_back (std::move (instance));
    }

    void cacheParamNames()
    {
        paramNames.clear();
        if (instance == nullptr)
            return;
        const auto& params = instance->getParameters();
        paramNames.reserve ((size_t) params.size());
        for (int i = 0; i < params.size(); ++i)
            if (params[i] != nullptr)
                paramNames.push_back ({ i, params[i]->getName (32) });
    }

    void listenToParameters()
    {
        if (instance == nullptr) return;
        touch.plugin = instance.get();
        for (auto* p : instance->getParameters())
            if (p != nullptr) p->addListener (&touch);
    }

    void stopListeningToParameters()
    {
        if (instance != nullptr)
            for (auto* p : instance->getParameters())
                if (p != nullptr) p->removeListener (&touch);
    }

    // Takes a key from another track (the plugin runs, has the second input, and has a source).
    bool keyed() const { return instance != nullptr && ! bypass && sidechainTrack >= 0 && instance->getTotalNumInputChannels() >= 4; }
    int latency() const { return instance != nullptr && ! bypass ? juce::jmax (0, instance->getLatencySamples()) : 0; }
};

// A named place on the timeline. The session keeps them sorted by start.
struct Marker
{
    juce::String name;
    juce::int64 start = 0;
    // The lock (see Clip::beatLocked): a beat-locked marker keeps the beat its position is on, in ticks.
    bool beatLocked = false;
    juce::int64 beatTicks = 0;
};

// A point of a clip's gain line. `at` is a SOURCE sample (the frame `offset` counts in), so trimming and splitting keep the point on the
// audio it was set on; `db` is the gain there.
struct ClipGainPoint
{
    juce::int64 at = 0;
    float db = 0.0f;
};

// A time-stretch anchor of a clip: the source sample and the sample of the stretched audio it lands on. Interior anchors only; the map adds
// the two ends (stretchMap below).
struct StretchWarp
{
    juce::int64 source = 0;
    juce::int64 out = 0;
};

// The stretch a clip is asked for (Editor::stretchClip): absolute values, the ratio relative to the source's length.
struct StretchParams
{
    double ratio = 1.0;     // new length / source length, 0.25..4
    double pitch = 0.0;     // semitones, -24..24
    bool fast = false;      // the fast setting (a 1024 transform, hop 256) instead of the high one (2048, hop 512)
    std::vector<StretchWarp> warp;
};

struct StretchResult
{
    juce::int64 lengthBefore = 0, lengthAfter = 0;
    juce::int64 offsetBefore = 0, offsetAfter = 0;
    double ratio = 1.0;
};

// One plugin of a clip's region effects (Editor::setClipEffects): its name and its whole state, as get_plugin_state returns it.
struct ClipEffect
{
    juce::String plugin;
    juce::MemoryBlock state;
};

// A piece of an audio file on a track. Clips cut from one file share one buffer (the audio pool), and undo copies share it too.
struct Clip
{
    juce::String name;
    juce::File file;                                     // the file it came from (kept when the audio is missing)
    std::shared_ptr<const juce::AudioBuffer<float>> audio; // two channels at the session's rate; null when the file is missing
    juce::int64 start = 0;                               // where the clip begins on the timeline
    juce::int64 offset = 0;                              // the sample of the source the clip begins at
    juce::int64 length = 0;                              // how many samples it plays
    float gainDb = 0.0f;
    juce::int64 fadeIn = 0, fadeOut = 0;                 // linear, in samples: from silence at the start, to silence at the end
    bool mute = false;
    int layer = 0;                                       // higher is on top; with equal layers the later index is on top (layered mode)
    std::vector<ClipGainPoint> gainEnv;                  // the clip gain line, sorted by `at`; empty = no line (the usual path)
    // Takes (F8): the clips one recording made share a takeGroup (-1 for a clip that is not a take); a loop recording's passes are numbered
    // by takeIndex from 0, the first pass first. `comp` marks a range that was comped from a take (Editor::compTake): it is not a take.
    int takeGroup = -1;
    int takeIndex = 0;
    bool comp = false;
    // The lock (Tempo.h): a beat-locked clip keeps the beat its start is on, in ticks of kTicksPerBeat, and its start follows the tempo map
    // (Session::placeStart and Session::relockBeats). Sample-locked, the default, it stays where it is in samples.
    bool beatLocked = false;
    juce::int64 beatTicks = 0;
    // Time stretch (Editor::stretchClip). `audio` is what plays: when stretched it is the rendered buffer, and offset, length, fades and gain
    // points are samples of it. `source` is the file's audio the render came from (null when not stretched); `stretch` is the new length
    // over the source's length, `pitch` in semitones, `warp` the interior anchors (empty = uniform).
    std::shared_ptr<const juce::AudioBuffer<float>> source;
    double stretch = 1.0;
    double pitch = 0.0;
    bool stretchFast = false;
    std::vector<StretchWarp> warp;
    // Region effects (P4): the plugin chain rendered onto the clip. `file` is then the rendered WAV, `fxOriginal` the file the chain was
    // rendered from and `fx` the chain, plugin by plugin, with each one's state. Empty fx = the clip plays its file as it is.
    juce::File fxOriginal;
    std::vector<ClipEffect> fx;

    juce::int64 end() const { return start + length; }
    bool isStretched() const { return stretch != 1.0 || pitch != 0.0 || ! warp.empty(); }
};

// The time map of a clip from its source to its audio: 0 -> 0, the interior anchors, and the source's end at its stretched length. With
// ratio 1 and no anchors it is the identity.
inline std::vector<pdsp::WarpAnchor> stretchMap (juce::int64 sourceLength, double ratio, const std::vector<StretchWarp>& warp)
{
    std::vector<pdsp::WarpAnchor> map { pdsp::WarpAnchor { 0.0, 0.0 } };
    for (const auto& w : warp)
        map.push_back (pdsp::WarpAnchor { (double) w.source, (double) w.out });
    map.push_back (pdsp::WarpAnchor { (double) sourceLength, (double) std::llround ((double) sourceLength * ratio) });
    return map;
}

// The frames of the two settings: the fast one makes half as many, and a noisy sound then pulses a little with them. Both windows last 43 ms
// at 48 kHz and at least 30 ms at any rate to 384 kHz, because one that holds less than a period of a low note (24 ms for a bass' lowest
// string) breaks it up.
inline pdsp::StretchSettings stretchSettings (bool fast, double rate)
{
    int times = 1;
    while (times < 8 && 2048 * times < 0.03 * rate)
        times *= 2;
    return { 2048 * times, (fast ? 1024 : 512) * times };
}

// The rendered audio of a source under a map, pitch and setting. Pure: it touches no session state, so the caller may run it without the lock.
inline std::shared_ptr<const juce::AudioBuffer<float>> renderStretched (const juce::AudioBuffer<float>& source,
                                                                         const std::vector<pdsp::WarpAnchor>& map, double pitch, bool fast, double rate)
{
    std::vector<const float*> channels;
    for (int ch = 0; ch < source.getNumChannels(); ++ch)
        channels.push_back (source.getReadPointer (ch));
    const juce::int64 length = source.getNumSamples();
    const auto transients = pdsp::attacksToProtect (channels, length, rate);
    const auto out = pdsp::stretchAndShift (channels, length, map, transients, pitch, stretchSettings (fast, rate));
    const int outLength = out.empty() ? 0 : (int) out[0].size();
    auto buffer = std::make_shared<juce::AudioBuffer<float>> ((int) out.size(), outLength);
    for (std::size_t ch = 0; ch < out.size(); ++ch)
        buffer->copyFrom ((int) ch, 0, out[ch].data(), outLength);
    return buffer;
}

// Why a stretch cannot be made of a source of `sourceLength` samples at `rate`, or "" when it can. The editor refuses with it and the project
// load keeps the clip unstretched with it as a warning. The limits are the ones the editor's dialogue shows: a ratio of 0.25 to 4, pitch
// of -24 to +24 semitones, a result of at most two hours, and anchors that keep their order with every segment's ratio in the same range.
inline juce::String stretchProblem (juce::int64 sourceLength, double rate, double ratio, double pitch, const std::vector<StretchWarp>& warp)
{
    if (! std::isfinite (ratio) || ! std::isfinite (pitch) || ! std::isfinite (rate) || rate <= 0.0)
        return "its numbers must be finite";
    if (ratio < 0.25 || ratio > 4.0)
        return "the ratio must be from 0.25 to 4 (a clip twice as long is 2, one half as long is 0.5)";
    if (pitch < -24.0 || pitch > 24.0)
        return "the pitch must be from -24 to +24 semitones";
    if (sourceLength < 1)
        return "the clip has no audio";
    const juce::int64 outLength = (juce::int64) std::llround ((double) sourceLength * ratio);
    if (outLength < 1)
        return "the stretched clip would have no samples; use a ratio that keeps at least one";
    if ((double) outLength > rate * 3600.0 * 2.0)
        return "the stretched clip would be longer than two hours; use a smaller ratio";
    juce::int64 prevSource = 0, prevOut = 0;
    for (const auto& w : warp)
    {
        if (w.source <= prevSource || w.source >= sourceLength)
            return "the warp anchors must be inside the clip, in increasing source order";
        if (w.out <= prevOut || w.out >= outLength)
            return "the warp anchors must be in increasing order, inside the stretched length";
        const double segment = (double) (w.out - prevOut) / (double) (w.source - prevSource);
        if (segment < 0.25 || segment > 4.0)
            return "each warp segment must stretch by 0.25 to 4 (its output length over its source length)";
        prevSource = w.source;
        prevOut = w.out;
    }
    const double last = (double) (outLength - prevOut) / (double) (sourceLength - prevSource);
    if (last < 0.25 || last > 4.0)
        return "the last warp segment must stretch by 0.25 to 4 (its output length over its source length)";
    return {};
}

// The render cache: a stretch of one source with the same parameters is rendered once and shared by the clips that have it (a split or a
// duplicate copies the Clip, buffer included). Entries are kept while a clip plays their audio. Message thread, under Session::lock where
// a clip changes.
struct StretchCacheEntry
{
    std::weak_ptr<const juce::AudioBuffer<float>> source; // weak: a playback snapshot can keep the audio after the source is gone
    double rate = 0.0, ratio = 1.0, pitch = 0.0;
    bool fast = false;
    std::vector<StretchWarp> warp;
    std::weak_ptr<const juce::AudioBuffer<float>> audio;
};

struct MidiNote
{
    double startBeat = 0.0;
    double durationBeats = 1.0;
    int pitch = 60;
    int velocity = 100;
    int channel = 1;
};

// A controller event of a MIDI clip, at a beat from the clip's start: a control change (kind Cc, `number` 0-127, `value` 0-127; the sustain pedal
// is CC 64), a pitch bend (Bend, `value` -8192 to 8191), channel pressure (Pressure, `value` 0-127), the pressure of one key (KeyPressure,
// `number` the pitch, `value` 0-127) or a program change (Program, `value` 0-127). `number` is 0 where the kind has none.
struct MidiController
{
    enum class Kind { Cc = 0, Bend = 1, Pressure = 2, KeyPressure = 3, Program = 4 };
    static constexpr int kKinds = 5;
    static const char* kindName (Kind k)   // the project file's word for it
    {
        static const char* const names[kKinds] = { "cc", "bend", "pressure", "key-pressure", "program" };
        return names[juce::jlimit (0, kKinds - 1, (int) k)];
    }
    // The message a clip plays and a MIDI file holds.
    juce::MidiMessage message() const
    {
        const int ch = juce::jlimit (1, 16, channel), n = juce::jlimit (0, 127, number), v = juce::jlimit (0, 127, value);
        switch (kind)
        {
            case Kind::Bend:        return juce::MidiMessage::pitchWheel (ch, juce::jlimit (0, 16383, value + 8192));
            case Kind::Pressure:    return juce::MidiMessage::channelPressureChange (ch, v);
            case Kind::KeyPressure: return juce::MidiMessage::aftertouchChange (ch, n, v);
            case Kind::Program:     return juce::MidiMessage::programChange (ch, v);
            case Kind::Cc:          break;
        }
        return juce::MidiMessage::controllerEvent (ch, n, v);
    }
    // The other way, all but the beat. False for a message that is none of these.
    bool read (const juce::MidiMessage& m)
    {
        number = 0;
        if (m.isController())           { kind = Kind::Cc; number = m.getControllerNumber(); value = m.getControllerValue(); }
        else if (m.isPitchWheel())      { kind = Kind::Bend; value = m.getPitchWheelValue() - 8192; }
        else if (m.isChannelPressure()) { kind = Kind::Pressure; value = m.getChannelPressureValue(); }
        else if (m.isAftertouch())      { kind = Kind::KeyPressure; number = m.getNoteNumber(); value = m.getAfterTouchValue(); }
        else if (m.isProgramChange())   { kind = Kind::Program; value = m.getProgramChangeNumber(); }
        else return false;
        channel = m.getChannel();
        return channel >= 1 && channel <= 16;
    }
    double beat = 0.0;
    Kind kind = Kind::Cc;
    int number = 0;
    int value = 0;
    int channel = 1;
};

// Which clip a clip is, while the program runs: a new clip has a new one, and a copied value keeps it, so an undo step, a snapshot of the
// session and a clip moved to another track are still the same clip. An index is not enough for who holds on to a clip (the piano roll): it
// becomes another clip's when an earlier one goes. Whoever makes a second clip from a clip gives one of them a new one. Never in a file: only
// the XML of an undo step carries it (toXml's `forUndo`).
struct ClipIdentity
{
    juce::uint64 value = next();
    bool operator== (const ClipIdentity&) const = default;

private:
    static juce::uint64 next()
    {
        static std::atomic<juce::uint64> last { 0 };
        return ++last;
    }
};

// In order of time, those of one beat as they were: what playback counts on (Session::firstControllerFrom).
inline void sortControllers (std::vector<MidiController>& list)
{
    std::stable_sort (list.begin(), list.end(), [] (const MidiController& a, const MidiController& b) { return a.beat < b.beat; });
}

struct MidiClip
{
    ClipIdentity identity;
    juce::String name;
    juce::int64 start = 0;
    juce::int64 length = 0;
    std::vector<MidiNote> notes;
    std::vector<MidiController> controllers; // in order of time (sortControllers): playback finds its place by bisection
    bool mute = false;
    bool beatLocked = false; // the lock of Clip::beatLocked; the notes already stay in beats
    juce::int64 beatTicks = 0;
    // The length in beats that `length` was rounded from at the last tempo change (0: none yet). Only Session::midiClipBeats reads it, and
    // only while it still gives `length`, so an edit of the length needs no reset. Not saved.
    double lengthBeats = 0.0;

    juce::int64 end() const { return start + length; }
};

// One alternative of a track's clips (P4 playlists). The playing playlist's clips are the track's own `clips` and `midiClips`, so its entry
// holds only its name; each other entry holds its clips. The name is the playlist's id: trimmed, non-empty and unique on its track.
struct Playlist
{
    juce::String name;
    std::vector<Clip> clips;
    std::vector<MidiClip> midiClips;
};

enum class AutoCurveType { Linear = 0, Step = 1, Smooth = 2 };

struct AutoPoint
{
    juce::int64 sample = 0;
    float value = 0.0f;
    AutoCurveType curve = AutoCurveType::Linear;
};

inline float autoNormToDb (float v)
{
    if (! std::isfinite (v))
        return -100.0f;
    v = juce::jlimit (0.0f, 1.0f, v);
    return -100.0f + v * 112.0f;
}

inline float dbToAutoNorm (float db)
{
    if (! std::isfinite (db))
        return 0.0f;
    return juce::jlimit (0.0f, 1.0f, (db + 100.0f) / 112.0f);
}

// What a lane does with the control it automates (F4). Read plays the lane only. Touch records while the control is held, Latch from the
// first touch until the transport stops (and keeps the last value), Write from the start of the pass until it stops. A pass that ends turns
// Write into Touch, so a second pass does not overwrite by accident. Saved as the lane's `mode` attribute ("read" when absent).
enum class AutoMode { Read = 0, Touch = 1, Latch = 2, Write = 3 };

inline const char* autoModeName (AutoMode m)
{
    switch (m)
    {
        case AutoMode::Touch: return "touch";
        case AutoMode::Latch: return "latch";
        case AutoMode::Write: return "write";
        case AutoMode::Read: break;
    }
    return "read";
}

// The mode a name ("read", "touch", "latch", "write", any case) stands for; false for anything else.
inline bool parseAutoMode (const juce::String& text, AutoMode& out)
{
    const auto t = text.trim().toLowerCase();
    if (t == "read") out = AutoMode::Read;
    else if (t == "touch") out = AutoMode::Touch;
    else if (t == "latch") out = AutoMode::Latch;
    else if (t == "write") out = AutoMode::Write;
    else return false;
    return true;
}

struct AutomationLane
{
    juce::String targetId; // "volume", "pan", or "plugin:<slot>:<param>"
    int slotIndex = -1;
    int paramIndex = -1;
    bool enabled = true;
    AutoMode mode = AutoMode::Read;
    // Set while an automation pass writes this lane: the lane is not played then (the fader, the pan or the plugin's own value is used).
    // Not saved and not undone; the writer clears it at the pass's end, and the snapshot copies it (Editor::setAutomationOverriding).
    bool overriding = false;
    std::vector<AutoPoint> points; // sorted by sample

    float evaluateAt (juce::int64 sample) const
    {
        auto clampUnit = [] (float v) { return std::isfinite (v) ? juce::jlimit (0.0f, 1.0f, v) : 0.0f; };
        if (points.empty())
            return 0.0f;
        if (points.size() == 1 || sample <= points.front().sample)
            return clampUnit (points.front().value);
        if (sample >= points.back().sample)
            return clampUnit (points.back().value);

        auto it = std::upper_bound (points.begin(), points.end(), sample,
                                    [] (juce::int64 s, const AutoPoint& p) { return s < p.sample; });
        if (it == points.begin())
            return clampUnit (points.front().value);
        const auto& p0 = *std::prev (it);
        const auto& p1 = *it;
        if (p1.sample <= p0.sample)
            return clampUnit (p1.value);
        if (p0.curve == AutoCurveType::Step)
            return clampUnit (p0.value);
        if (! std::isfinite (p0.value) || ! std::isfinite (p1.value))
            return 0.0f;
        const double t = juce::jlimit (0.0, 1.0, (double) (sample - p0.sample) / (double) (p1.sample - p0.sample));
        const double mu = p0.curve == AutoCurveType::Smooth ? (t * t * (3.0 - 2.0 * t)) : t;
        const float val = (float) ((double) p0.value + ((double) p1.value - (double) p0.value) * mu);
        return clampUnit (val);
    }
};

enum class TrackKind { Audio, Midi, Bus };

// Software input monitoring (F6): an armed audio track plays its device input instead of its clips, in Auto while the transport is stopped or
// a take records, in In always. Saved as the track's `monitor` attribute (off, auto or in); an absent attribute is off.
enum class MonitorMode { Off, Auto, In };
inline const char* monitorName (MonitorMode mode)
{
    return mode == MonitorMode::In ? "in" : (mode == MonitorMode::Auto ? "auto" : "off");
}
// Reads "off", "auto" or "in" (any case). Returns false and leaves `mode` alone for anything else.
inline bool parseMonitorMode (const juce::String& text, MonitorMode& mode)
{
    const auto s = text.trim().toLowerCase();
    if (s == "off") { mode = MonitorMode::Off; return true; }
    if (s == "auto") { mode = MonitorMode::Auto; return true; }
    if (s == "in") { mode = MonitorMode::In; return true; }
    return false;
}

struct AuxSend
{
    int targetTrack = -1;
    float levelDb = 0.0f;
    bool preFader = false;
    bool mute = false;
};

// Fixed-size, zero-allocation active MIDI note ledger (16 channels x 128 pitches = 2048 bits).
// Tracks sounding notes per track on the audio thread so transport seeks, loop wraps, and track mutes flush NoteOffs.
struct ActiveNoteMask
{
    std::array<std::uint64_t, 32> words {};

    bool any() const noexcept
    {
        for (auto w : words)
            if (w != 0)
                return true;
        return false;
    }

    bool isActive (int channel, int pitch) const noexcept
    {
        const int ch = std::clamp (channel, 1, 16) - 1;
        const int p = std::clamp (pitch, 0, 127);
        const std::size_t idx = (std::size_t) (ch * 2 + (p >> 6));
        return (words[idx] & (std::uint64_t (1) << (p & 63))) != 0;
    }

    void set (int channel, int pitch) noexcept
    {
        const int ch = std::clamp (channel, 1, 16) - 1;
        const int p = std::clamp (pitch, 0, 127);
        const std::size_t idx = (std::size_t) (ch * 2 + (p >> 6));
        words[idx] |= (std::uint64_t (1) << (p & 63));
    }

    void clear (int channel, int pitch) noexcept
    {
        const int ch = std::clamp (channel, 1, 16) - 1;
        const int p = std::clamp (pitch, 0, 127);
        const std::size_t idx = (std::size_t) (ch * 2 + (p >> 6));
        words[idx] &= ~(std::uint64_t (1) << (p & 63));
    }

    void reset() noexcept
    {
        words.fill (0);
    }

    void updateFromBuffer (const juce::MidiBuffer& buf) noexcept
    {
        for (const auto meta : buf)
        {
            const auto msg = meta.getMessage();
            if (msg.isNoteOn())
                set (msg.getChannel(), msg.getNoteNumber());
            else if (msg.isNoteOff())
                clear (msg.getChannel(), msg.getNoteNumber());
            else if (msg.isAllNotesOff() || msg.isAllSoundOff())
                reset();
        }
    }

    void appendNoteOffs (juce::MidiBuffer& dest, int sampleOffset = 0) const
    {
        for (int ch = 0; ch < 16; ++ch)
        {
            for (int half = 0; half < 2; ++half)
            {
                std::uint64_t w = words[(std::size_t) (ch * 2 + half)];
                while (w != 0)
                {
                    const int bit = std::countr_zero (w);
                    w &= ~(std::uint64_t (1) << bit);
                    const int pitch = half * 64 + bit;
                    dest.addEvent (juce::MidiMessage::noteOff (ch + 1, pitch), sampleOffset);
                }
            }
        }
    }
};

// The keys, sustain pedals, pitch wheels and channel pressure held down live on a track (its input and the piano roll's preview), on the audio thread.
struct LiveHeld
{
    ActiveNoteMask notes;
    std::array<int, 16> pedal {}, bend {}, pressure {};   // up, centred and none: 0

    // The events of [offset, offset + count) of the block's live input.
    void update (const juce::MidiBuffer& input, int offset, int count) noexcept
    {
        for (const auto metadata : input)
        {
            if (metadata.samplePosition < offset || metadata.samplePosition >= offset + count || metadata.numBytes < 2)
                continue;
            const auto* d = metadata.data;
            const int kind = d[0] & 0xF0, channel = (d[0] & 0x0F) + 1;
            const auto i = (std::size_t) channel - 1;
            if (kind == 0xD0) pressure[i] = d[1];
            if (metadata.numBytes < 3) continue;
            if (kind == 0x90 && d[2] != 0)
                notes.set (channel, d[1]);
            else if (kind == 0x80 || kind == 0x90)
                notes.clear (channel, d[1]);
            else if (kind == 0xB0 && d[1] == 64)
                pedal[i] = d[2];
            else if (kind == 0xE0)
                bend[i] = (d[1] | (d[2] << 7)) - 8192;
        }
    }

    // A key whose note is not in `sounding` (a clip's note-off ended it) is held no more.
    void keepOnly (const ActiveNoteMask& sounding) noexcept
    {
        for (std::size_t w = 0; w < notes.words.size(); ++w)
            notes.words[w] &= sounding.words[w];
    }

    // Lets go of what is not down in `now` any more, and adds it to `ended` and `channels` (a bit each, for a pedal or a wheel): its release never came here.
    void letGo (const LiveHeld& now, ActiveNoteMask& ended, juce::uint16& channels) noexcept
    {
        for (std::size_t w = 0; w < notes.words.size(); ++w)
        {
            ended.words[w] |= notes.words[w] & ~now.notes.words[w];
            notes.words[w] &= now.notes.words[w];
        }
        for (std::size_t i = 0; i < pedal.size(); ++i)
        {
            if ((pedal[i] != 0 && now.pedal[i] == 0) || (bend[i] != 0 && now.bend[i] == 0) || (pressure[i] != 0 && now.pressure[i] == 0))
                channels = (juce::uint16) (channels | (1u << i));
            if (now.pedal[i] == 0) pedal[i] = 0;
            if (now.bend[i] == 0) bend[i] = 0;
            if (now.pressure[i] == 0) pressure[i] = 0;
        }
    }
};

// A group of tracks: its links (gain, mute, solo, arm) make the members move together while the group is active, and its VCA
// offset (vcaDb) is added to the fader of every member. Saved in the project, changed through Editor.
struct TrackGroup
{
    juce::String name;
    juce::uint32 colour = 0;           // ARGB; 0 = none
    bool active = true;                // the links below apply only while this is on (the VCA offset always applies)
    bool gain = true, mute = true, solo = true, arm = true;
    float vcaDb = 0.0f;                // -100..+12
};

// A mixer scene: a named snapshot of the mix (no plugin settings, no clips). Its strips are by track index: removing or moving a track
// removes or moves its strip and renumbers the send targets (Session::removeTrack, moveTrack), and a track added after the save has no
// strip, so a recall leaves it alone. Where such a track is moved before a recorded one, a strip that is not `recorded` holds its place.
// A slot is named with its plugin so a recall never switches the bypass of a different one.
struct SceneInsert
{
    juce::String plugin;
    bool bypass = false;
};
struct SceneStrip
{
    bool recorded = true;               // false: the scene knows nothing of this track; the rest of the strip means nothing
    float gainDb = 0.0f, pan = 0.0f;
    float width = 1.0f;                 // the stereo width (Track::width)
    bool mute = false, solo = false;
    std::vector<AuxSend> sends;
    std::vector<SceneInsert> inserts;   // the chain's slots, in order
    std::optional<SceneInsert> instrument;  // the MIDI track's instrument, when it has one (its bypass only)
};
struct SceneVca
{
    juce::String group;                 // by name: group indices move when a group is removed
    float vcaDb = 0.0f;
};
struct Scene
{
    juce::String name;
    float masterDb = 0.0f;
    std::vector<SceneInsert> masterInserts;
    std::vector<SceneStrip> strips;
    std::vector<SceneVca> vcas;

    bool records (int track) const { return track >= 0 && track < (int) strips.size() && strips[(size_t) track].recorded; }
    int recordedCount() const { return (int) std::count_if (strips.begin(), strips.end(), [] (const SceneStrip& s) { return s.recorded; }); }
    // A place held at the end says nothing that a missing strip does not.
    void trimStrips() { while (! strips.empty() && ! strips.back().recorded) strips.pop_back(); }
};

// What a reader gets of a node's stats: the timed blocks it was in, and its load in them as fractions of a block's time.
struct EngineLoad
{
    juce::int64 blocks = 0;
    double loadAverage = 0.0, loadPeak = 0.0;

    // The one order of "slowest first": by average load, then peak. Two equal nodes keep their places (the tracks in order, then the master).
    static bool slower (const EngineLoad& a, const EngineLoad& b) noexcept
    {
        return a.loadAverage != b.loadAverage ? a.loadAverage > b.loadAverage : a.loadPeak > b.loadPeak;
    }
};

// The engine stats of one node (a track, a bus, the master): its share of each timed block as a fraction of the block's time (1 = the whole
// block). `seconds` is this block's time, summed over the block's chunks, and is cleared when the block is recorded: the audio thread's own,
// under Session::lock. The rest is over the timed blocks. It is written under Session::lock only (the timed block, a clear), so there is one
// writer at a time and a load and a store do; it is atomic so the message thread reads it without the lock, which the callback would miss.
struct EngineNode
{
    double seconds = 0.0;
    std::atomic<double> loadSum { 0.0 }, loadPeak { 0.0 };
    std::atomic<juce::int64> blocks { 0 };
    static_assert (std::atomic<double>::is_always_lock_free && std::atomic<juce::int64>::is_always_lock_free, "the audio thread writes these");

    void addLoad (double load) noexcept
    {
        loadSum.store (loadSum.load (std::memory_order_relaxed) + load, std::memory_order_relaxed);
        if (load > loadPeak.load (std::memory_order_relaxed)) loadPeak.store (load, std::memory_order_relaxed);
        // last, and released: a reader that sees this count sees the loads of every block in it
        blocks.store (blocks.load (std::memory_order_relaxed) + 1, std::memory_order_release);
    }

    void clear() noexcept
    {
        seconds = 0.0;
        loadSum.store (0.0, std::memory_order_relaxed);
        loadPeak.store (0.0, std::memory_order_relaxed);
        blocks.store (0, std::memory_order_relaxed);
    }

    // Any thread that may read the node. A block recorded meanwhile can be in the sum and not yet in the count: one block's error, for a read-out.
    EngineLoad read() const noexcept
    {
        EngineLoad r;
        r.blocks = blocks.load (std::memory_order_acquire);
        r.loadAverage = r.blocks > 0 ? loadSum.load (std::memory_order_relaxed) / (double) r.blocks : 0.0;
        r.loadPeak = loadPeak.load (std::memory_order_relaxed);
        return r;
    }
};

// What the window's engine report says of the session (Session::engineFigures): the whole block's load, and which node is the slowest.
struct EngineFigures : EngineLoad
{
    juce::int64 overBudget = 0;
    juce::String slowestNode;
};

// The engine stats of the session (Session::engineStats); each track holds its own node.
struct EngineStats
{
    EngineNode whole;                             // the blocks timed: whole.blocks is their count
    EngineNode master;                            // the master chain's share
    std::atomic<juce::int64> overBudget { 0 };    // blocks whose time is longer than the time they last; written as the nodes are
    // A clear that the next locked block makes (Session::requestEngineStatsReset). Released false after the fields are cleared, so a reader
    // that finds it false (acquire) never sees the figures from before the clear.
    std::atomic<bool> resetPending { false };
};

// Audio thread: adds the time its scope takes to `seconds`. It reads the clock twice and allocates nothing, takes no lock.
struct EngineScope
{
    explicit EngineScope (double& accumulator) noexcept : seconds (accumulator), began (juce::Time::getHighResolutionTicks()) {}
    ~EngineScope() { seconds += juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - began); }
    double& seconds;
    const juce::int64 began;
};

struct Track
{
    using TrackKind = ::olympus::TrackKind;
    using AuxSend = ::olympus::AuxSend;

    Track() = default;
    ~Track()
    {
        auto* later = FreeLater::current();
        if (later == nullptr) return;
        later->audio.push_back (std::move (frozenAudio));
        for (auto* list : clipLists())
            for (auto& c : *list)
            {
                later->audio.push_back (std::move (c.audio));
                later->audio.push_back (std::move (c.source));
            }
    }

    juce::String name;
    juce::uint32 colour = 0;                             // ARGB; 0 = automatic (the palette by index)
    bool polarity = false;                               // both channels inverted, at the source (before the chain)
    int group = -1;                                      // index into Session::groups, -1 = none
    TrackKind kind = TrackKind::Audio;
    bool isBus() const { return kind == TrackKind::Bus; }
    // The track's place in the order the tracks are processed and summed, once a track has been moved (Session::moveTrack); kNoMixOrder: its
    // place in the list. Floating-point sums depend on their order, so a move must not change it.
    static constexpr int kNoMixOrder = std::numeric_limits<int>::max();
    int mixOrder = kNoMixOrder;
    int outputTrack = -1;                                // -1 = Master, >= 0 = target Bus track index
    std::vector<AuxSend> sends;
    std::vector<Clip> clips;                             // may be empty: an empty track is valid; the playing playlist's clips
    std::vector<MidiClip> midiClips;
    // The track's alternatives of its clips (P4 playlists). Empty: one implicit playlist, "Playlist 1", is playing. Otherwise the entry at
    // activePlaylist holds only the name (the playing clips are above) and every other entry holds its own clips, so a walk over every
    // entry visits the clips that do not play. The order is stable: a switch moves the vectors, it does not reorder the entries.
    std::vector<Playlist> playlists;
    int activePlaylist = 0;
    bool isMidi = false;
    std::unique_ptr<BasicSynth> synth;
    std::unique_ptr<Slot> instrument;
    float gainDb = 0.0f;                                 // the fader
    float pan = 0.0f;                                    // -1 (left) .. 1 (right), a balance: see Session::panGains
    float width = 1.0f;                                  // -1 .. 1: 1 as is, 0 mono, -1 channels swapped (mid and side); see Session::widthGains
    bool mute = false, solo = false;
    bool soloIsolate = false;                            // other tracks' solo does not silence it (its own mute does)
    bool soloSafe = false;                               // its solo cannot be changed: by a direct set, a group link or a scene recall
    bool mutePreSends = true;                            // false: its own mute leaves the pre-fader sends sounding
    // Recording (Record.h): armed tracks take the device inputs inputLeft and inputRight (-1 = mono, the left input on both sides). Session
    // state, saved in the project as attributes; not undone.
    bool armed = false;
    int inputLeft = 0, inputRight = 1;
    MonitorMode monitor = MonitorMode::Off;              // software input monitoring (F6): see Session::monitoringInput
    std::vector<std::unique_ptr<Slot>> chain;
    std::vector<AutomationLane> automation;
    bool showAutomation = false;
    bool showTakes = false;                              // the take lanes under the track (a view setting, saved; Arrange.cpp)
    juce::String activeAutoTarget { "volume" };
    bool frozen = false;
    juce::File frozenFile;
    std::shared_ptr<const juce::AudioBuffer<float>> frozenAudio;
    std::atomic<float> peakL { 0.0f }, peakR { 0.0f };   // post fader and pan; the audio thread keeps the max, the display resets them

    int keyWaitPre = 0, keyWaitPost = 0;                 // what the slots before and after the fader wait for their keys (updateLatenciesLocked)

    void settleSlots() noexcept
    {
        if (instrument != nullptr) instrument->settle();
        for (auto& s : chain) s->settle();
    }

    // The sum of the instrument and chain reported latencies, without the waits for a key (0 when frozen, since latency is baked out).
    int latency() const
    {
        if (frozen)
            return 0;
        int sum = instrument != nullptr ? instrument->latency() : 0;
        for (auto& s : chain) sum += s->latency();
        return juce::jmax (0, sum);
    }
    // latency() with the waits for a key: how late the track's audio leaves its chain (a bus adds what its input is late by).
    int delayWithKeys() const { return latency() + (frozen ? 0 : keyWaitPre + keyWaitPost); }
    bool hasPostFader() const
    {
        for (const auto& s : chain)
            if (s->postFader) return true;
        return false;
    }
    // The part of latency() that comes after the fader: the fader's signal is that much less late than the track's output.
    int postLatency() const
    {
        if (frozen)
            return 0;
        int sum = keyWaitPost;
        for (const auto& s : chain)
            if (s->postFader) sum += s->latency();
        return juce::jmax (0, sum);
    }
    // The name of the playlist that plays ("Playlist 1" for a track with none of its own).
    juce::String playingPlaylistName() const
    {
        if (playlists.empty()) return "Playlist 1";
        return juce::isPositiveAndBelow (activePlaylist, (int) playlists.size()) ? playlists[(size_t) activePlaylist].name : juce::String();
    }
    // Every playlist's name in order, the implicit one included.
    // The playlist that plays (0 for a track with none of its own).
    int playingPlaylist() const { return playlists.empty() ? 0 : activePlaylist; }
    juce::StringArray playlistNames() const
    {
        juce::StringArray names;
        if (playlists.empty()) names.add ("Playlist 1");
        for (const auto& p : playlists) names.add (p.name);
        return names;
    }
    // Every clip vector of the track: the playing clips, then each other playlist's. A walk that reads or changes every clip uses these.
    std::vector<std::vector<Clip>*> clipLists()
    {
        std::vector<std::vector<Clip>*> out { &clips };
        for (auto& p : playlists) out.push_back (&p.clips);
        return out;
    }
    std::vector<const std::vector<Clip>*> clipLists() const
    {
        std::vector<const std::vector<Clip>*> out { &clips };
        for (const auto& p : playlists) out.push_back (&p.clips);
        return out;
    }
    std::vector<std::vector<MidiClip>*> midiClipLists()
    {
        std::vector<std::vector<MidiClip>*> out { &midiClips };
        for (auto& p : playlists) out.push_back (&p.midiClips);
        return out;
    }
    std::vector<const std::vector<MidiClip>*> midiClipLists() const
    {
        std::vector<const std::vector<MidiClip>*> out { &midiClips };
        for (const auto& p : playlists) out.push_back (&p.midiClips);
        return out;
    }
    // The smallest "Playlist N" that no playlist of the track has (case-insensitively), for a new playlist or one left unnamed.
    juce::String freePlaylistName() const
    {
        const auto names = playlistNames();
        for (int n = 1; ; ++n)
        {
            const auto candidate = "Playlist " + juce::String (n);
            if (! names.contains (candidate, true)) return candidate;
        }
    }
    // The end of the last clip that plays (0 with none). The playing playlist decides the track's length: a clip on another playlist does
    // not play, so it does not lengthen the render.
    juce::int64 length() const
    {
        juce::int64 n = 0;
        for (auto& c : clips) n = juce::jmax (n, c.end());
        for (auto& mc : midiClips) n = juce::jmax (n, mc.end());
        if (frozen && frozenAudio != nullptr)
            n = juce::jmax (n, (juce::int64) frozenAudio->getNumSamples());
        return n;
    }

    // for the audio thread, set under the session's lock
    juce::AudioBuffer<float> scratch;
    juce::AudioBuffer<float> busInput;                   // 2 x kBlockSize, accumulated audio for Bus tracks
    // kBlockSize, the post-fader output (its first two channels) for sends, buses and sidechains; as wide as scratch with a post-fader slot
    juce::AudioBuffer<float> postScratch;
    juce::MidiBuffer midi;                               // this node's own MIDI scratch (runChain), sized by updateLatenciesLocked: nodes run side by side
    DelayLine mainDelay;                                 // the main output's compensation: to the bus it feeds, or to Master (see updateLatenciesLocked)
    std::vector<DelayLine> sendDelays;                   // parallel to sends: each send's own compensation, to its bus
    std::vector<const Track*> sendLineBus;               // parallel to sendDelays: the bus each line was made for (nullptr: none)
    std::vector<bool> sendLinePreFader;                  // parallel to sendDelays: whether the send each line was made for is pre-fader
    bool delayDirty = false;                             // a line holds audio from a block that ran (cleared when the track is skipped)
    ActiveNoteMask activeNotes;
    bool pendingNoteFlush = false;
    ActiveNoteMask releasedNotes;                        // notes of a clip that stopped playing while they sounded: ended in the next block (releaseStoppedLocked)
    LiveHeld live;                                       // what is held down live on it: an edit of its clips does not end that
    juce::uint16 releasedChannels = 0;                   // channels whose sustain pedal, pitch bend or pressure that clip had set
    EngineNode engine;                                   // this track's engine stats (Session::engineStats): with the track, so a removed one takes them
};

// `file` with `extension` added when it has none of `known` ("mid;midi"). It never takes the place of what follows a dot in the name
// ("Song v1.2" is "Song v1.2.olympus").
inline juce::File withAddedExtension (const juce::File& file, const juce::String& known, const juce::String& extension)
{
    return file.hasFileExtension (known) ? file : file.getSiblingFile (file.getFileName() + extension);
}
inline juce::File withProjectExtension (const juce::File& file) { return withAddedExtension (file, "olympus", ".olympus"); }
inline juce::File withMidiExtension (const juce::File& file) { return withAddedExtension (file, "mid;midi", ".mid"); }

// A finished file under its temporary name, and the name it gets.
struct PendingFile { juce::File temp, target; };

// Moves a run's finished files into place, all or none. Each file already there is moved aside first and put back if any move fails, so an
// error leaves the earlier files as they were and deletes the temporary ones; one that cannot be put back is named, with where it is.
// `move` is replaceable so the checks can make a move fail.
inline bool moveIntoPlace (const std::vector<PendingFile>& files, juce::String& error,
                           const std::function<bool (const juce::File&, const juce::File&)>& move = [] (const juce::File& from, const juce::File& to) { return from.moveFileTo (to); })
{
    std::vector<PendingFile> backups;   // temp: where the old file waits; target: its name
    std::vector<juce::File> placed;
    const auto fail = [&] (const juce::String& why)
    {
        juce::String lost;
        for (auto& f : placed) f.deleteFile();
        for (auto& b : backups)
            if (! move (b.temp, b.target))
                lost << " The earlier " << b.target.getFileName() << " could not be put back: it is now " << b.temp.getFullPathName() << ".";
        for (auto& f : files) f.temp.deleteFile();
        error = why + (lost.isEmpty() ? juce::String (" Nothing was changed.") : lost);
        return false;
    };
    for (const auto& f : files)
    {
        if (f.target.existsAsFile())
        {
            const auto aside = f.target.getSiblingFile ("." + f.target.getFileNameWithoutExtension() + ".old" + f.target.getFileExtension())
                                         .getNonexistentSibling();   // one already there may be the only copy of an earlier file
            if (! move (f.target, aside))
                return fail ("Cannot replace " + f.target.getFullPathName() + " (is it open elsewhere?).");
            backups.push_back ({ aside, f.target });
        }
        if (! move (f.temp, f.target))
            return fail ("Cannot move the export into place as " + f.target.getFullPathName() + ".");
        placed.push_back (f.target);
    }
    for (auto& b : backups)
        b.temp.deleteFile();
    return true;
}

struct RenderOptions
{
    juce::File folder;
    double tailSeconds = 0.0; // after the audio ends, so a reverb or delay can ring out
    bool writeMix = true;     // mix.wav, the sum of the stems, with the master gain
    bool writeStems = true;   // the stems; off, only mix.wav is written (the mix still runs every track together)
    int bits = 32;            // 16, 24 or 32 (32 is float: it cannot clip, and stems are for editing later)
};

struct RenderResult
{
    struct Stem { juce::String track, file; double peakDb = -200.0; };
    std::vector<Stem> stems;
    juce::String mixFile;
    double mixPeakDb = -200.0;
    double seconds = 0.0;
    bool stopped = false;     // the progress callback asked for the render to stop; its files of this run were deleted
};

// What an edit changes, copied out and back for undo. Clips share their audio, so a copy is cheap.
struct EditState
{
    std::vector<std::vector<Clip>> clips; // per track
    std::vector<std::vector<MidiClip>> midiClips; // per track
    std::vector<std::vector<Playlist>> playlists; // per track: the entries as they are (the playing one holds only its name)
    std::vector<int> activePlaylist;              // per track
    std::vector<std::vector<AutomationLane>> automation; // per track
    struct Mix
    {
        juce::String name;
        float gainDb = 0.0f, pan = 0.0f;
        float width = 1.0f;
        bool mute = false, solo = false;
        bool soloIsolate = false, soloSafe = false;
        bool mutePreSends = true;
        MonitorMode monitor = MonitorMode::Off;
    };
    std::vector<Mix> mix; // per track
    std::vector<float> groupVcaDb; // per group (the VCA offset is undone with the fader)
    float masterDb = 0.0f;
    std::vector<std::shared_ptr<const Scene>> scenes;
    TempoMap tempo;
    std::vector<Marker> markers;
    juce::int64 loopStart = 0, loopEnd = 0;
    bool loopOn = false;
    bool punchOn = false;
    juce::int64 punchStart = 0, punchEnd = 0;
    bool metronomeOn = false;
};

struct PlaybackSnapshot
{
    struct Track
    {
        std::vector<Clip> clips;
        std::vector<MidiClip> midiClips;
        std::vector<AutomationLane> automation;
        TrackKind kind = TrackKind::Audio;
        int outputTrack = -1;
        std::vector<AuxSend> sends;
        bool isMidi = false;
        bool hasMidiPlugin = false;
        float gainDb = 0.0f;
        float pan = 0.0f;
        float width = 1.0f;
        float vcaDb = 0.0f;                  // the group's VCA offset, added to the fader and to a volume lane
        bool polarity = false;
        bool mute = false;
        bool solo = false;
        bool soloIsolate = false;
        bool mutePreSends = true;
        bool armed = false;
        bool frozen = false;
        std::shared_ptr<const juce::AudioBuffer<float>> frozenAudio;
    };
    std::vector<Track> tracks;
    juce::uint32 trackOrder = 0;             // Session::trackOrder when it was published
    std::vector<int> topoOrder;
    std::vector<juce::AudioBuffer<float>> busInputs;
    std::vector<juce::AudioBuffer<float>> postScratches;
    std::vector<bool> audibleScratch, preOnlyScratch;
    float masterDb = 0.0f;
    double sampleRate = 0.0;
    TempoMap tempo;
    bool metronomeOn = false;
    bool layered = false;      // the session's layered flag (clip layers, crossfades); off = the clips are summed, as before version 4
    int crossfadeSamples = 0;  // the crossfade length at the session's rate
};
} // namespace olympus
