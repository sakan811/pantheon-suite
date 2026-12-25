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

// One session: a timeline of tracks, each with clips of audio, a chain of plugins and a fader, pan, mute and solo; the markers, the
// loop, the tempo and the metronome; and what is done with them (play, render stems, save). No interface in here: the window, the
// MCP server and the tests all talk to this.
//
//   Clip     a piece of an audio file placed on a track: where it starts on the timeline, where in the file it begins, how long, gain, fades
//   Track    clips summed, then the chain, then the stereo width, the fader and the balance pan; its meters
//   Slot     one plugin of a chain: a live instance, its settings are the instance's own state
//   Marker   a named place on the timeline
//
// Every position on the timeline is in samples at the session's rate (see Tempo.h for the tempo and the grid).
//
// Threads: everything that changes the tracks, a chain or the timeline holds `lock`; the audio callback of the window tries it and falls
// back to the lock-free playback snapshot when `lock` is held. Offline rendering holds it throughout. The audio pool is touched on the message thread only.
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
    void parameterValueChanged (int, float) override {}
    void parameterGestureChanged (int index, bool starting) override
    {
        touchedParam = index;
        touching = starting;
    }
};

struct Slot
{
    juce::String plugin;                                 // the plugin's name, as the catalog knows it
    bool bypass = false;
    bool postFader = false;                              // a track or bus slot that runs after the fader and pan (the chain keeps its order)
    float wet = 1.0f;                                    // 0.0 (dry) .. 1.0 (wet)
    int sidechainTrack = -1;                             // -1 = none, >= 0 = source track index for sidechain input (ch 2-3)
    juce::AudioBuffer<float> dryScratch;                 // sized to >= 2 x kBlockSize off the audio thread for wet/dry blending
    std::unique_ptr<juce::AudioPluginInstance> instance; // null while the plugin is not installed on this machine
    juce::MemoryBlock savedState;                        // what a missing plugin had, kept so a project that is saved again does not lose it
    LatencyWatch* watch = nullptr;                       // the session's listener on `instance`, removed before the instance goes
    ParamTouchWatch touch;                               // hears the gestures of the instance's parameters (listenToParameters)
    // The parameters' names, read once when the slot is made (message thread, outside Session::lock). A plugin with thousands of parameters
    // (a sampler) takes long to name them all, and the arrangement's snapshot is rebuilt under the lock on every edit: it reads this list.
    struct ParamName { int index = 0; juce::String name; };
    std::vector<ParamName> paramNames;

    Slot() = default;
    Slot (const Slot&) = delete;
    Slot& operator= (const Slot&) = delete;
    ~Slot()
    {
        stopListeningToParameters(); // while the instance still exists: its parameters hold the listener's pointer
        if (instance != nullptr && watch != nullptr) instance->removeListener (watch);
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
        if (instance != nullptr)
            for (auto* p : instance->getParameters())
                if (p != nullptr) p->addListener (&touch);
    }

    void stopListeningToParameters()
    {
        if (instance != nullptr)
            for (auto* p : instance->getParameters())
                if (p != nullptr) p->removeListener (&touch);
    }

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

// The rendered audio of a source under a map, pitch and setting. Pure: it touches no session state, so the caller may run it without the lock.
inline std::shared_ptr<const juce::AudioBuffer<float>> renderStretched (const juce::AudioBuffer<float>& source,
                                                                         const std::vector<pdsp::WarpAnchor>& map, double pitch, bool fast, double rate)
{
    std::vector<const float*> channels;
    for (int ch = 0; ch < source.getNumChannels(); ++ch)
        channels.push_back (source.getReadPointer (ch));
    const juce::int64 length = source.getNumSamples();
    pdsp::StretchSettings settings;
    if (fast)
    {
        settings.fftSize = 1024;
        settings.hop = 256;
    }
    const auto transients = pdsp::detectTransients (channels, length, rate);
    const auto out = pdsp::stretchAndShift (channels, length, map, transients, pitch, settings);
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

// The engine stats of one node (a track, a bus, the master): its share of each timed block as a fraction of the block's time (1 = the whole
// block). `seconds` is this block's time, summed over the block's chunks, and is cleared when the block is recorded; the rest is over the
// timed blocks. Written on the audio thread under Session::lock, read there or under the same lock.
struct EngineNode
{
    double seconds = 0.0;
    double loadSum = 0.0, loadPeak = 0.0;
    juce::int64 blocks = 0;
    void addLoad (double load) noexcept
    {
        loadSum += load;
        if (load > loadPeak) loadPeak = load;
        ++blocks;
    }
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

    // The sum of the instrument and chain reported latencies (0 when frozen, since latency is baked out).
    int latency() const
    {
        if (frozen)
            return 0;
        int sum = instrument != nullptr ? instrument->latency() : 0;
        for (auto& s : chain) sum += s->latency();
        return juce::jmax (0, sum);
    }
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
        int sum = 0;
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

class Session
{
public:
    LatencyWatch latencyWatch;                 // declared before the slots: they remove their listener from it (Slot::~Slot)
    Catalog catalog;
    mutable juce::CriticalSection lock;
    // Message thread: told before each saved plugin is made (`ms` < 0) and after it (`ms` is how long it took), while a project loads, so the
    // window can show where a slow load is and keep answering. Empty for the server and the checks.
    struct LoadProgress { int done = 0, total = 0; juce::String plugin; double ms = -1.0; };
    std::function<void (const LoadProgress&)> onLoadProgress;
    int loadSlotsDone = 0, loadSlotsTotal = 0;

    std::atomic<int> missedBlocks { 0 };       // processBlock calls whose try-lock failed (PlaybackProbe reads it; nothing else does)
    // Engine stats of the real-time path (processBlock's locked blocks; not the snapshot fallback, not renderStems): the whole block's load, the
    // master chain's, and the blocks over budget (a load above 1). Under `lock`; resetEngineStats and measureEngine clear them.
    struct EngineStats
    {
        EngineNode whole;                 // the blocks timed: whole.blocks is their count
        EngineNode master;                // the master chain's share
        juce::int64 overBudget = 0;       // blocks whose time is longer than the time they last
    };
    EngineStats engineStats;
    // true while renderStems runs: it holds `lock` for the whole render, so the message thread (the timer, the paint) must not wait for
    // it: it tries the lock or skips, and reads the plugins only when this is false.
    std::atomic<bool> renderBusy { false };
    bool renderRunning() const { return renderBusy.load(); }
    std::atomic<bool> recording { false };
    std::atomic<juce::uint64> revision { 1 };
    void bumpRevision() { revision.fetch_add (1, std::memory_order_release); }
    std::vector<std::unique_ptr<Track>> tracks;
    std::vector<TrackGroup> groups;    // changed through Editor; the links and the VCA offset read them
    // The VCA offset a track hears: its group's, 0 for a track in no group. Under the lock.
    float vcaDbOfLocked (int track) const
    {
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) return 0.0f;
        const int g = tracks[(size_t) track]->group;
        return juce::isPositiveAndBelow (g, (int) groups.size()) ? groups[(size_t) g].vcaDb : 0.0f;
    }
    // The tracks a change to `track` reaches through a link (`link` is one of TrackGroup's switches): the track alone when `alone`, or when
    // it is in no active group or the group does not link that; otherwise every member of its group. Under the lock.
    std::vector<int> linkedTracksLocked (int track, bool alone, bool TrackGroup::*link) const
    {
        std::vector<int> out { track };
        if (alone || ! juce::isPositiveAndBelow (track, (int) tracks.size())) return out;
        const int g = tracks[(size_t) track]->group;
        if (! juce::isPositiveAndBelow (g, (int) groups.size())) return out;
        const auto& grp = groups[(size_t) g];
        if (! grp.active || ! (grp.*link)) return out;
        out.clear();
        for (int i = 0; i < (int) tracks.size(); ++i)
            if (tracks[(size_t) i]->group == g)
                out.push_back (i);
        return out;
    }
    double sampleRate = 0.0; // 0 until the first clip is added
    std::atomic<double> atomicSampleRate { 44100.0 }; // lock-free mirror for audio-thread reads before acquiring lock
    juce::File projectFile;
    juce::String name { "Untitled" };
    bool dirty = false;
    juce::StringArray warnings; // what the last load could not do

    // ---- live MIDI & lock-free playback snapshot -----------------------------------------------------------------------
    MidiFifo liveMidiFifo;                 // the piano roll's preview: its producer is the message thread
    // Hardware input (F7): several MIDI input threads push, under inputMidiLock; the audio thread is the only consumer and takes no lock. The
    // recorder keeps its notes (midiRecorder) and the armed MIDI tracks play them, in both passes.
    MidiFifo inputMidiFifo;
    juce::SpinLock inputMidiLock;
    MidiRecorder midiRecorder;             // what a MIDI take keeps (Synth.h); started and stopped by beginRecording and stopRecording
    std::array<PlaybackSnapshot, 2> snapshots;
    std::atomic<int> activeSnapshot { 0 };
    std::atomic<bool> snapshotValid { false };

    void publishPlaybackSnapshotLocked()
    {
        const int cur = activeSnapshot.load (std::memory_order_relaxed);
        const int next = 1 - cur;
        while (snapshotReaders[(size_t) next].load (std::memory_order_acquire) != 0)
            std::this_thread::yield();
        auto& dst = snapshots[(size_t) next];
        dst.trackOrder = trackOrder;
        dst.tracks.resize (tracks.size());
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            const auto& src = *tracks[i];
            auto& t = dst.tracks[i];
            t.clips = src.clips;
            t.midiClips = src.midiClips;
            t.automation = src.automation;
            t.kind = src.kind;
            t.outputTrack = src.outputTrack;
            t.sends = src.sends;
            t.isMidi = src.isMidi;
            t.hasMidiPlugin = (src.instrument != nullptr && src.instrument->instance != nullptr && ! src.instrument->bypass);
            if (! t.hasMidiPlugin)
            {
                for (const auto& s : src.chain)
                {
                    if (s->instance != nullptr && ! s->bypass && s->instance->acceptsMidi())
                    {
                        t.hasMidiPlugin = true;
                        break;
                    }
                }
            }
            t.gainDb = src.gainDb;
            t.pan = src.pan;
            t.width = src.width;
            t.vcaDb = vcaDbOfLocked ((int) i);
            t.polarity = src.polarity;
            t.mute = src.mute;
            t.solo = src.solo;
            t.soloIsolate = src.soloIsolate;
            t.mutePreSends = src.mutePreSends;
            t.armed = src.armed;
            t.frozen = src.frozen;
            t.frozenAudio = src.frozenAudio;
        }
        std::vector<int> snapInLat, snapOutLat;
        computeRoutingLocked (dst.topoOrder, snapInLat, snapOutLat);
        dst.busInputs.resize (tracks.size());
        dst.postScratches.resize (tracks.size());
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            dst.busInputs[i].setSize (2, kBlockSize, false, true, false);
            dst.postScratches[i].setSize (2, kBlockSize, false, true, false);
        }
        dst.audibleScratch.assign (tracks.size(), false);
        dst.preOnlyScratch.assign (tracks.size(), false);
        dst.masterDb = masterDb;
        dst.layered = layered;
        dst.crossfadeSamples = crossfadeSamples;
        dst.sampleRate = sampleRate;
        if (sampleRate > 0.0)
            atomicSampleRate.store (sampleRate, std::memory_order_relaxed);
        dst.tempo = tempo;
        dst.metronomeOn = metronomeOn;
        activeSnapshot.store (next, std::memory_order_release);
        snapshotValid.store (true, std::memory_order_release);
    }

    // ---- the timeline ---------------------------------------------------------------------------------------------------
    TempoMap tempo;                 // tempo.sampleRate is the session's rate whenever that is set
    float masterDb = 0.0f;          // a gain on the sum of the tracks
    std::vector<std::unique_ptr<Slot>> masterChain; // master bus FX chain (after tracks sum, before masterDb and metronome)
    std::atomic<float> masterPeakL { 0.0f }, masterPeakR { 0.0f }; // max since the display last read them
    LiveLoudness liveLoudness;      // the master's momentary, short-term and integrated loudness, fed by processBlock's rolling blocks
    bool loudnessStopped = true;    // audio thread: the last block was a stopped pass, so the next rolling block restarts the integrated value
    std::vector<Marker> markers;    // sorted by start
    // The mixer scenes, in the order they were saved. A scene is never changed in place, so an undo step shares it instead of copying it.
    std::vector<std::shared_ptr<const Scene>> scenes;
    // The index of the scene of this name (trimmed, any case), -1 when there is none. Under the lock.
    int findSceneLocked (const juce::String& sceneName) const
    {
        const auto wanted = sceneName.trim();
        for (size_t i = 0; i < scenes.size(); ++i)
            if (scenes[i]->name.equalsIgnoreCase (wanted))
                return (int) i;
        return -1;
    }
    // For a scene's recall (Editor), which writes sends and bypasses directly: whether a send would close a loop, and the follow-up after.
    bool sendWouldCycleLocked (int from, int to) const { return wouldCreateCycleLocked (from, to); }
    void routingChangedLocked()
    {
        updateLatenciesLocked();
        refreshMonitoringLocked();
    }
    // The mix as it is now, as a scene of this name. Under the lock.
    Scene captureSceneLocked (const juce::String& sceneName) const
    {
        Scene scene;
        scene.name = sceneName;
        scene.masterDb = masterDb;
        for (const auto& s : masterChain)
            scene.masterInserts.push_back ({ s->plugin, s->bypass });
        for (const auto& t : tracks)
        {
            SceneStrip strip;
            strip.gainDb = t->gainDb;
            strip.pan = t->pan;
            strip.width = t->width;
            strip.mute = t->mute;
            strip.solo = t->solo;
            strip.sends = t->sends;
            for (const auto& s : t->chain)
                strip.inserts.push_back ({ s->plugin, s->bypass });
            if (t->instrument != nullptr)
                strip.instrument = SceneInsert { t->instrument->plugin, t->instrument->bypass };
            scene.strips.push_back (std::move (strip));
        }
        for (const auto& g : groups)
            scene.vcas.push_back ({ g.name, g.vcaDb });
        return scene;
    }
    juce::int64 loopStart = 0, loopEnd = 0;
    bool loopOn = false;
    // Punch (F5): a take recorded from the punch-in to the punch-out is trimmed to that range at the stop (Record.h). Only with layers.
    bool punchOn = false;
    juce::int64 punchStart = 0, punchEnd = 0;
    bool metronomeOn = false;       // a click on every beat, a higher one on the bar; not in the stems
    bool snapOn = true;             // view settings, saved with the project
    Grid grid = Grid::Quarter;
    // Layers (F3). A new project is layered; a loaded one without the attribute is not (its clips keep being summed). crossfadeSamples is
    // crossfadeMs at the session's rate, recomputed by updateCrossfadeLocked whenever either changes.
    bool layered = true;
    int crossfadeMs = 10;           // 0..2000
    int crossfadeSamples = 0;
    void updateCrossfadeLocked()
    {
        crossfadeSamples = sampleRate > 0.0 ? (int) std::llround ((double) crossfadeMs * sampleRate / 1000.0) : 0;
    }
    // 1 + the highest takeGroup over every clip of every track and playlist, or 0 when there is none: the group a new recording takes. Under the lock.
    int nextTakeGroupLocked() const
    {
        int highest = -1;
        for (const auto& t : tracks)
        {
            for (const auto& c : t->clips)
                highest = juce::jmax (highest, c.takeGroup);
            for (const auto& p : t->playlists)
                for (const auto& c : p.clips)
                    highest = juce::jmax (highest, c.takeGroup);
        }
        return highest + 1;
    }
    // 1 + the highest layer on the track, or 0 for an empty track (or one that is not there): a new clip goes on top. Under the lock.
    int nextLayerLocked (int track) const
    {
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) return 0;
        const auto& clips = tracks[(size_t) track]->clips;
        if (clips.empty()) return 0;
        int highest = clips.front().layer;
        for (const auto& c : clips)
            highest = juce::jmax (highest, c.layer);
        return highest + 1;
    }

    // ---- software input monitoring (F6) -----------------------------------------------------------------------------------
    // `anyMonitoring` is true while some armed audio track has a monitor mode on. It is kept by refreshMonitoringLocked (under the lock) after
    // every change of arm, mode or the track list, and the audio callback reads it so that the device's inputs are handed over only when needed.
    // setLiveInputs gives the session the device's inputs for one block (stack pointers, valid while the transport runs); liveInputOffset is
    // where the transport's block starts in that device block, set by the transport before each processBlock.
    std::atomic<bool> anyMonitoring { false };
    int liveInputOffset = 0;
    void refreshMonitoringLocked()
    {
        // an armed MIDI track counts too: while the transport is stopped it plays its live input, which only the stopped pass runs
        bool any = false;
        for (const auto& t : tracks)
            any = any || (t->armed && ! t->isBus() && (t->isMidi || t->monitor != MonitorMode::Off));
        anyMonitoring.store (any);
    }
    // Audio thread, from DeviceCallback::deviceBlock: `byAbsolute[a]` is the device's samples of absolute input a (nullptr when it is off),
    // `count` entries, `samples` per channel. The array lives on the caller's stack for the block; nullptr ends it.
    void setLiveInputs (const float* const* byAbsolute, int count, int samples)
    {
        liveInputs = byAbsolute;
        liveInputCount = count;
        liveInputSamples = samples;
    }

    // ---- the monitor chain ----------------------------------------------------------------------------------------------
    // The plugins the headphones hear (a correction plugin, say): run on the playback block by processMonitor, after processBlock, and
    // by nothing else. Not in the project, not in a render, not an undo step: it belongs to the headphones. Saved in its own file (saveMonitor).
    std::vector<std::unique_ptr<Slot>> monitor;
    std::atomic<bool> monitorBypass { false };   // read by the audio callback without the lock: atomic

    bool isOffline() const { return offline; }

    Session()
    {
        formats.registerBasicFormats();
        masterScratch.setSize (2, kBlockSize, false, true, false);
        monitorScratch.setSize (kMaxMonitorChannels, kBlockSize, false, true, false);
        snapshotScratch.setSize (2, kBlockSize, false, true, false);
        midiScratch.ensureSize (32768);
        snapshotMidiScratch.ensureSize (16384);
        liveMidiScratch.ensureSize (16384);
        inputMidiScratch.ensureSize (16384);
    }
    ~Session()
    {
        for (auto& t : tracks)
        {
            if (t->instrument != nullptr && t->instrument->instance != nullptr)
                t->instrument->instance->setPlayHead (nullptr);
            for (auto& s : t->chain)
                if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        }
        for (auto& s : masterChain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        for (auto& s : monitor)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    }

    // ---- tracks ---------------------------------------------------------------------------------------------------------
    // A track with one clip at sample 0 covering the whole file (the first file sets the session's rate).
    bool addTrack (const juce::File& file, juce::String trackName, juce::String& error)
    {
        auto audio = loadPooled (file, error);
        if (audio == nullptr)
            return false;
        auto track = std::make_unique<Track>();
        track->name = trackName.isNotEmpty() ? trackName : file.getFileNameWithoutExtension();
        Clip clip;
        clip.name = file.getFileNameWithoutExtension();
        clip.file = file;
        clip.audio = audio;
        clip.length = audio->getNumSamples();
        clip.layer = 0; // the only clip of a new track (nextLayerLocked of an empty track)
        track->clips.push_back (std::move (clip));
        const juce::ScopedLock sl (lock);
        makeTrackLocked (*track);
        tracks.push_back (std::move (track));
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    // A track with no clips. Returns its index.
    int addEmptyTrack (juce::String trackName)
    {
        auto track = std::make_unique<Track>();
        const juce::ScopedLock sl (lock);
        track->name = trackName.isNotEmpty() ? trackName : "Track " + juce::String ((int) tracks.size() + 1);
        makeTrackLocked (*track);
        tracks.push_back (std::move (track));
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return (int) tracks.size() - 1;
    }

    // A MIDI track with a built-in synth. Sets sampleRate = 44100.0 if unset. Returns its index.
    int addMidiTrack (juce::String trackName)
    {
        auto track = std::make_unique<Track>();
        track->kind = TrackKind::Midi;
        track->isMidi = true;
        track->synth = std::make_unique<BasicSynth>();
        const juce::ScopedLock sl (lock);
        track->name = trackName.isNotEmpty() ? trackName : "MIDI " + juce::String ((int) tracks.size() + 1);
        const bool setInitialRate = (sampleRate <= 0.0);
        if (setInitialRate)
            setSampleRateLocked (44100.0);
        tempo.sampleRate = sampleRate;
        makeTrackLocked (*track);
        tracks.push_back (std::move (track));
        if (setInitialRate)
            prepareLocked (false);
        else
            updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return (int) tracks.size() - 1;
    }

    // A Bus / Group track that sums routed tracks and aux sends, runs a plugin chain, and routes to Master or another Bus.
    int addBusTrack (const juce::String& busName, juce::String& error)
    {
        juce::ignoreUnused (error);
        auto track = std::make_unique<Track>();
        track->kind = TrackKind::Bus;
        track->isMidi = false;
        const juce::ScopedLock sl (lock);
        track->name = busName.isNotEmpty() ? busName : "Bus " + juce::String ((int) tracks.size() + 1);
        makeTrackLocked (*track);
        tracks.push_back (std::move (track));
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return (int) tracks.size() - 1;
    }

    bool setTrackOutput (int track, int targetBus, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        if (targetBus < -1 || targetBus >= (int) tracks.size()) { error = "No bus track " + juce::String (targetBus); return false; }
        if (targetBus == track) { error = "A track cannot route to itself."; return false; }
        if (targetBus >= 0)
        {
            if (! tracks[(size_t) targetBus]->isBus())
            {
                error = "Target track '" + tracks[(size_t) targetBus]->name + "' is not a bus.";
                return false;
            }
            if (wouldCreateCycleLocked (track, targetBus))
            {
                error = "Routing '" + tracks[(size_t) track]->name + "' to '" + tracks[(size_t) targetBus]->name + "' would create a feedback cycle.";
                return false;
            }
        }
        auto& t = *tracks[(size_t) track];
        if (t.outputTrack == targetBus)
            return true;
        t.outputTrack = targetBus;
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool setTrackSend (int track, int targetBus, float levelDb, bool preFader, bool mute, juce::String& error)
    {
        if (! std::isfinite (levelDb))
        {
            error = "Send level must be a finite number.";
            return false;
        }
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        if (! juce::isPositiveAndBelow (targetBus, (int) tracks.size())) { error = "No bus track " + juce::String (targetBus); return false; }
        if (targetBus == track) { error = "A track cannot send to itself."; return false; }
        if (! tracks[(size_t) targetBus]->isBus())
        {
            error = "Target track '" + tracks[(size_t) targetBus]->name + "' is not a bus.";
            return false;
        }
        if (wouldCreateCycleLocked (track, targetBus))
        {
            error = "Sending from '" + tracks[(size_t) track]->name + "' to '" + tracks[(size_t) targetBus]->name + "' would create a feedback cycle.";
            return false;
        }
        const float clampedDb = juce::jlimit (-100.0f, 12.0f, levelDb);
        auto& sends = tracks[(size_t) track]->sends;
        for (auto& s : sends)
        {
            if (s.targetTrack == targetBus)
            {
                s.levelDb = clampedDb;
                s.preFader = preFader;
                s.mute = mute;
                updateLatenciesLocked();
                publishPlaybackSnapshotLocked();
                dirty = true;
                return true;
            }
        }
        sends.push_back ({ targetBus, clampedDb, preFader, mute });
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool removeTrackSend (int track, int sendIndex, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        auto& sends = tracks[(size_t) track]->sends;
        if (! juce::isPositiveAndBelow (sendIndex, (int) sends.size()))
        {
            error = "No send " + juce::String (sendIndex) + " on track " + juce::String (track);
            return false;
        }
        sends.erase (sends.begin() + sendIndex);
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool setTrackSends (int track, const std::vector<AuxSend>& newSends, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        auto oldSends = tracks[(size_t) track]->sends;
        tracks[(size_t) track]->sends.clear();
        for (const auto& snd : newSends)
        {
            if (! std::isfinite (snd.levelDb))
            {
                tracks[(size_t) track]->sends = std::move (oldSends);
                error = "Send level must be a finite number.";
                return false;
            }
            if (! juce::isPositiveAndBelow (snd.targetTrack, (int) tracks.size()))
            {
                tracks[(size_t) track]->sends = std::move (oldSends);
                error = "No bus track " + juce::String (snd.targetTrack);
                return false;
            }
            if (snd.targetTrack == track)
            {
                tracks[(size_t) track]->sends = std::move (oldSends);
                error = "A track cannot send to itself.";
                return false;
            }
            if (! tracks[(size_t) snd.targetTrack]->isBus())
            {
                tracks[(size_t) track]->sends = std::move (oldSends);
                error = "Target track '" + tracks[(size_t) snd.targetTrack]->name + "' is not a bus.";
                return false;
            }
            if (wouldCreateCycleLocked (track, snd.targetTrack))
            {
                tracks[(size_t) track]->sends = std::move (oldSends);
                error = "Sending from '" + tracks[(size_t) track]->name + "' to '" + tracks[(size_t) snd.targetTrack]->name + "' would create a feedback cycle.";
                return false;
            }
            const float clampedDb = juce::jlimit (-100.0f, 12.0f, snd.levelDb);
            auto& sends = tracks[(size_t) track]->sends;
            bool updated = false;
            for (auto& existing : sends)
            {
                if (existing.targetTrack == snd.targetTrack)
                {
                    existing.levelDb = clampedDb;
                    existing.preFader = snd.preFader;
                    existing.mute = snd.mute;
                    updated = true;
                    break;
                }
            }
            if (! updated)
                sends.push_back ({ snd.targetTrack, clampedDb, snd.preFader, snd.mute });
        }
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool canSidechainTrack (int track, int sourceTrack, juce::String& error) const
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
        if (sourceTrack < -1 || sourceTrack >= (int) tracks.size()) { error = "No track " + juce::String (sourceTrack); return false; }
        if (sourceTrack == track) { error = "A track cannot sidechain from itself."; return false; }
        if (sourceTrack >= 0 && wouldCreateCycleLocked (sourceTrack, track))
        {
            error = "Sidechaining '" + tracks[(size_t) track]->name + "' from '" + tracks[(size_t) sourceTrack]->name + "' would create a feedback cycle.";
            return false;
        }
        return true;
    }

    // A source needs an installed plugin with a second stereo input: feedSidechain would silently drop the route otherwise, so the
    // refusal names the plugin. Clearing (-1) is always allowed; a missing plugin is refused too (it has no input to read).
    static bool sidechainInputOk (const Slot& s, int sourceTrack, juce::String& error)
    {
        if (sourceTrack < 0) return true;
        if (s.instance == nullptr)
        {
            error = "'" + s.plugin + "' is not installed on this machine, so it cannot be keyed from another track.";
            return false;
        }
        if (s.instance->getTotalNumInputChannels() < 4)
        {
            error = "'" + s.plugin + "' has no sidechain input, so it cannot be keyed from another track.";
            return false;
        }
        return true;
    }

    // Whether a slot may take this sidechain source, with nothing changed: setSlotSidechain's checks, so a caller that sets two things
    // at once (set_plugin_wet) can refuse before it changes either.
    bool checkSidechainRoute (int track, int slot, int sourceTrack, juce::String& error) const
    {
        const juce::ScopedLock sl (lock);
        auto* s = slotAt (track, slot, error);
        if (s == nullptr) return false;
        if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
        if (sourceTrack < -1 || sourceTrack >= (int) tracks.size()) { error = "No track " + juce::String (sourceTrack); return false; }
        if (sourceTrack == track) { error = "A track cannot sidechain from itself."; return false; }
        if (sourceTrack >= 0 && wouldCreateCycleLocked (sourceTrack, track))
        {
            error = "Sidechaining '" + tracks[(size_t) track]->name + "' from '" + tracks[(size_t) sourceTrack]->name + "' would create a feedback cycle.";
            return false;
        }
        return sidechainInputOk (*s, sourceTrack, error);
    }

    bool setSlotSidechain (int track, int slot, int sourceTrack, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! checkSidechainRoute (track, slot, sourceTrack, error))
            return false;
        auto* s = slotAt (track, slot, error);
        if (s->sidechainTrack == sourceTrack)
            return true;
        s->sidechainTrack = sourceTrack;
        updateLatenciesLocked();
        dirty = true;
        return true;
    }

    // Appends a clip of the file to a track, at `startSample` on the timeline: from `offset` in the file, for `length` samples (0 = to the
    // end of the file). The file is read into the pool BEFORE the lock is taken (the audio callback only tries it, so a decode under it
    // would silence every block); the clip is checked and inserted under the lock, so a refusal changes nothing. Returns the clip's index
    // on the track, -1 with the reason in `error`.
    int addClip (int track, const juce::File& file, juce::int64 startSample, juce::String& error, juce::int64 offset = 0, juce::int64 length = 0)
    {
        {
            const juce::ScopedLock sl (lock);
            if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return -1; }
        }
        auto audio = loadPooled (file, error);
        if (audio == nullptr)
            return -1;
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return -1; }
        const juce::int64 available = audio->getNumSamples();
        const juce::int64 play = length > 0 ? length : available - offset;
        if (offset < 0 || offset >= available || play < 1 || offset + play > available)
        {
            error = "The file is " + juce::String (available) + " samples long: a clip from sample " + juce::String (offset) + " for "
                    + juce::String (play) + " samples does not fit in it.";
            return -1;
        }
        Clip clip;
        clip.name = file.getFileNameWithoutExtension();
        clip.file = file;
        clip.audio = audio;
        clip.start = juce::jmax ((juce::int64) 0, startSample);
        clip.offset = offset;
        clip.length = play;
        clip.layer = nextLayerLocked (track); // a new take goes on top of the track
        auto& clips = tracks[(size_t) track]->clips;
        clips.push_back (std::move (clip));
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
        return (int) clips.size() - 1;
    }

    // The audio of a file, shared with every clip that plays it: a file already in the pool is not read again. The first file sets the
    // session's rate (and tempo.sampleRate) and prepares the tracks' plugins and their latency compensation for it, for addTrack and
    // addClip alike. Null, with the reason, if the file cannot be read.
    std::shared_ptr<const juce::AudioBuffer<float>> loadPooled (const juce::File& file, juce::String& error)
    {
        double rate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            rate = sampleRate;
        }
        auto audio = pooledAudio (file, rate, error);
        if (audio != nullptr)
        {
            const juce::ScopedLock sl (lock);
            if (sampleRate <= 0.0)
            {
                setSampleRateLocked (rate);
                prepareLocked (false); // every track's plugins at the new rate, and the latency compensation (addClip never prepares)
                publishPlaybackSnapshotLocked();
            }
        }
        return audio;
    }

    bool removeTrack (int index, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) tracks.size())) { error = "No track " + juce::String (index); return false; }
        if (tracks[(size_t) index]->instrument != nullptr && tracks[(size_t) index]->instrument->instance != nullptr)
            tracks[(size_t) index]->instrument->instance->setPlayHead (nullptr);
        for (auto& s : tracks[(size_t) index]->chain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        tracks.erase (tracks.begin() + index);
        removeTrackFromScenesLocked (index);
        refreshMonitoringLocked();
        for (auto& t : tracks)
        {
            if (t->outputTrack == index) t->outputTrack = -1;
            else if (t->outputTrack > index) --t->outputTrack;
            t->sends.erase (std::remove_if (t->sends.begin(), t->sends.end(),
                                            [index] (const AuxSend& snd) { return snd.targetTrack == index; }),
                            t->sends.end());
            for (auto& snd : t->sends)
                if (snd.targetTrack > index) --snd.targetTrack;
            for (auto& slot : t->chain)
            {
                if (slot->sidechainTrack == index) slot->sidechainTrack = -1;
                else if (slot->sidechainTrack > index) --slot->sidechainTrack;
            }
        }
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    // The scenes follow a removed track as the live mix does: its strip goes, and every send target above it moves down one.
    void removeTrackFromScenesLocked (int index)
    {
        for (auto& shared : scenes)
        {
            auto scene = std::make_shared<Scene> (*shared);
            if (index < (int) scene->strips.size())
                scene->strips.erase (scene->strips.begin() + index);
            scene->trimStrips();
            for (auto& strip : scene->strips)
            {
                strip.sends.erase (std::remove_if (strip.sends.begin(), strip.sends.end(),
                                                   [index] (const AuxSend& snd) { return snd.targetTrack == index; }),
                                   strip.sends.end());
                for (auto& snd : strip.sends)
                    if (snd.targetTrack > index) --snd.targetTrack;
            }
            shared = std::move (scene);
        }
    }

    // The index a track has after the track at `from` was moved to `to`; -1 (none, the master) stays -1.
    static int movedIndex (int index, int from, int to)
    {
        if (index == from) return to;
        if (from < to && index > from && index <= to) return index - 1;
        if (to < from && index >= to && index < from) return index + 1;
        return index;
    }

    // Moves a track to another place in the list. Every index that names a track (outputs, sends, sidechains, the scenes) is renumbered, and the
    // tracks keep the order they are processed and summed in (Track::mixOrder), so nothing that is heard changes. A frozen track moves too.
    bool moveTrack (int from, int to, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        const int n = (int) tracks.size();
        for (int index : { from, to })
            if (! juce::isPositiveAndBelow (index, n)) { error = "No track " + juce::String (index); return false; }
        if (from == to)
            return true;
        const auto order = mixOrderLocked();
        for (int place = 0; place < n; ++place)
            tracks[(size_t) order[(size_t) place]]->mixOrder = place;
        if (from < to) std::rotate (tracks.begin() + from, tracks.begin() + from + 1, tracks.begin() + to + 1);
        else std::rotate (tracks.begin() + to, tracks.begin() + from, tracks.begin() + from + 1);
        bool asListed = true;
        for (int i = 0; i < n; ++i)
            asListed = asListed && tracks[(size_t) i]->mixOrder == i;
        for (auto& t : tracks)
        {
            if (asListed) t->mixOrder = Track::kNoMixOrder;   // moved back: the project is as it was
            t->outputTrack = movedIndex (t->outputTrack, from, to);
            for (auto& snd : t->sends)
                snd.targetTrack = movedIndex (snd.targetTrack, from, to);
            for (auto& slot : t->chain)
                slot->sidechainTrack = movedIndex (slot->sidechainTrack, from, to);
        }
        moveTrackInScenesLocked (from, to);
        ++trackOrder;
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
        return true;
    }

    // The scenes follow a moved track: its strip goes with it. A track with no strip (added after the save) that lands before a recorded one
    // gets a strip that records nothing, so every other strip still names its own track.
    void moveTrackInScenesLocked (int from, int to)
    {
        for (auto& shared : scenes)
        {
            auto scene = std::make_shared<Scene> (*shared);
            auto& strips = scene->strips;
            SceneStrip none;
            none.recorded = false;
            while ((int) strips.size() <= juce::jmax (from, to))
                strips.push_back (none);
            auto moved = std::move (strips[(size_t) from]);
            strips.erase (strips.begin() + from);
            strips.insert (strips.begin() + to, std::move (moved));
            scene->trimStrips();
            for (auto& strip : strips)
                for (auto& snd : strip.sends)
                    snd.targetTrack = movedIndex (snd.targetTrack, from, to);
            shared = std::move (scene);
        }
    }

    // Puts a copy of a track right after it and returns the copy's index (-1: refused, nothing changed). `project` is the session as
    // Editor::captureStructuralXml wrote it: the mix settings, the plugins with their states and the automation come through the project's own
    // reader, so a setting that is saved is copied too, and a plugin that is not installed stays a slot with its settings. The clips and the
    // frozen audio are copied from the track itself (the audio is shared, and a file that has gone since it was read is no loss), as is the
    // routing, which that reader could not check on one track. Nothing feeds the copy: a copied bus is silent until a track is routed to it.
    // It is not armed, or REC would record the input twice. Message thread: the plugins are made here, outside the lock.
    int duplicateTrack (int index, const juce::XmlElement& project, const juce::String& trackName, juce::String& error, juce::StringArray* problems = nullptr)
    {
        double rate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            if (! juce::isPositiveAndBelow (index, (int) tracks.size())) { error = "No track " + juce::String (index); return -1; }
            rate = sampleRate;
        }
        const juce::XmlElement* saved = nullptr;
        int place = 0;
        for (auto* e : project.getChildWithTagNameIterator ("Track"))
            if (place++ == index) saved = e;
        if (saved == nullptr) { error = "Track " + juce::String (index) + " could not be read."; return -1; }

        juce::XmlElement alone ("OlympusProject");
        auto* e = new juce::XmlElement (*saved);
        alone.addChildElement (e);
        for (const char* tag : { "Clip", "MidiClip", "Playlist", "Send" })
            e->deleteAllChildElementsWithTagName (tag);
        for (const char* attribute : { "group", "outputTrack", "mixOrder", "frozen", "armed" })
            e->removeAttribute (attribute);
        for (auto* slot : e->getChildWithTagNameIterator ("Slot"))
            slot->removeAttribute ("sidechainTrack");
        auto parsed = parseXml (alone, {}, rate);
        if (parsed.tracks.size() != 1) { error = "Track " + juce::String (index) + " could not be read."; return -1; }
        auto copy = std::move (parsed.tracks.front());

        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) tracks.size()) || tracks[(size_t) index]->chain.size() != copy->chain.size())
        {
            error = "Track " + juce::String (index) + " changed while it was copied.";
            return -1;
        }
        const auto& source = *tracks[(size_t) index];
        copy->name = trackName.trim().isNotEmpty() ? trackName.trim() : freeCopyNameLocked (source.name);
        copy->group = source.group;
        copy->outputTrack = source.outputTrack;
        copy->sends = source.sends;
        for (size_t i = 0; i < source.chain.size(); ++i)
            copy->chain[i]->sidechainTrack = source.chain[i]->sidechainTrack;
        copy->clips = source.clips;
        copy->midiClips = source.midiClips;
        copy->playlists = source.playlists;
        copy->activePlaylist = source.activePlaylist;
        copy->frozen = source.frozen;
        copy->frozenFile = source.frozenFile;
        copy->frozenAudio = source.frozenAudio;
        std::map<int, int> takeGroups;   // the copy's takes are takes of their own
        int nextGroup = nextTakeGroupLocked();
        for (auto* list : copy->clipLists())
            for (auto& c : *list)
                if (c.takeGroup >= 0)
                {
                    const auto [it, isNew] = takeGroups.try_emplace (c.takeGroup, nextGroup);
                    if (isNew) ++nextGroup;
                    c.takeGroup = it->second;
                }
        for (auto* list : copy->midiClipLists())
            for (auto& mc : *list)
                mc.identity = {};
        makeTrackLocked (*copy);
        tracks.push_back (std::move (copy));
        const int last = (int) tracks.size() - 1;
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
        moveTrack (last, index + 1, error);   // renumbers the routing and the scenes, and the other tracks keep their places in the sums
        if (problems != nullptr)
            problems->addArray (parsed.problems);
        return index + 1;
    }

    // "Vox copy", or "Vox copy 2" and so on: a track is found by its name, so a copy never takes one that is there.
    juce::String freeCopyNameLocked (const juce::String& original) const
    {
        const auto base = original + " copy";
        const auto taken = [this] (const juce::String& candidate)
        {
            return std::any_of (tracks.begin(), tracks.end(), [&] (const auto& t) { return t->name.equalsIgnoreCase (candidate); });
        };
        if (! taken (base)) return base;
        for (int n = 2; ; ++n)
            if (const auto candidate = base + " " + juce::String (n); ! taken (candidate)) return candidate;
    }

    // The tracks' indices in the order they are processed and summed: by mixOrder, and by index where that is not set or repeated.
    std::vector<int> mixOrderLocked() const
    {
        std::vector<int> order (tracks.size());
        std::iota (order.begin(), order.end(), 0);
        std::stable_sort (order.begin(), order.end(), [this] (int a, int b) { return tracks[(size_t) a]->mixOrder < tracks[(size_t) b]->mixOrder; });
        return order;
    }

    // Clears the engine stats of every node and of the session (the message thread; the audio thread writes them under the same lock).
    void resetEngineStats()
    {
        const juce::ScopedLock sl (lock);
        engineStats = {};
        for (auto& t : tracks)
            t->engine = {};
    }

    // Message thread (get_engine_stats, the checks): plays the session as processBlock does, over [fromSeconds, fromSeconds + seconds), in blocks
    // of `blockFrames` through one buffer made here, so the engine stats (cleared first) describe this run and nothing else. It changes no
    // project state: not the XML, the dirty flag, the revision or the undo. A muted track, or one a solo leaves silent, is skipped by
    // processBlock and costs little, so it adds little to the load. The next playback starts from cleared delay lines. Returns false with the
    // reason and the fix in `refusal` when it cannot run, and then changes nothing.
    bool measureEngine (double fromSeconds, double seconds, int blockFrames, TempoMap::Refusal& refusal)
    {
        if (tracks.empty())
        {
            refusal = { "The session has no tracks, so there is nothing to measure.", "Add a track (add_track) or open a project, then measure again." };
            return false;
        }
        if (! (sampleRate > 0.0))
        {
            refusal = { "The session has no sample rate yet.", "Add an audio file or open a project first, so the rate is set." };
            return false;
        }
        if (renderRunning())
        {
            refusal = { "A render is running, and it holds the engine.", "Wait for the render to finish, or cancel it, then measure." };
            return false;
        }
        if (recording.load())
        {
            refusal = { "A take is recording.", "Stop recording, then measure." };
            return false;
        }
        const juce::int64 total = (juce::int64) std::llround (seconds * sampleRate);
        const juce::int64 from = (juce::int64) std::llround (fromSeconds * sampleRate);
        if (total <= 0 || blockFrames < 1 || blockFrames > 8192)
        {
            refusal = { "The measure needs a length above 0 and a block of 1 to 8192 frames.", "Give 'seconds' above 0 and 'block_frames' from 16 to 8192." };
            return false;
        }
        juce::AudioBuffer<float> buffer (2, blockFrames);   // made once here: the loop below allocates nothing
        resetEngineStats();
        missedBlocks.store (0);
        for (juce::int64 done = 0; done < total;)
        {
            const int n = (int) juce::jmin ((juce::int64) blockFrames, total - done);
            juce::AudioBuffer<float> view (buffer.getArrayOfWritePointers(), 2, n);
            processBlock (view, from + done);
            done += n;
        }
        requestDelayClear (true);
        return true;
    }

    struct EngineNodeReport
    {
        juce::String kind;                 // "track", "bus" or "master"
        int track = -1;                    // the track's index; -1 for the master
        juce::String name;
        bool frozen = false;
        bool freezable = false;            // set_track frozen would take it: a track (not a bus), not frozen, no post-fader plugin, with a plugin or a synth, and clips
        bool postFader = false;            // it has a post-fader plugin, so it cannot be frozen
        juce::StringArray plugins;         // the instrument's and the chain's plugin names, in order
        juce::int64 blocks = 0;            // the timed blocks it was in
        double loadAverage = 0.0, loadPeak = 0.0;   // fractions of a block's time
    };

    // Under `lock`: every node with its stats, the slowest first (by average load, then peak). A removed track is not in the list.
    std::vector<EngineNodeReport> engineNodesLocked() const
    {
        std::vector<EngineNodeReport> out;
        const auto fill = [] (const EngineNode& node, EngineNodeReport& r)
        {
            r.blocks = node.blocks;
            r.loadAverage = node.blocks > 0 ? node.loadSum / (double) node.blocks : 0.0;
            r.loadPeak = node.loadPeak;
        };
        const auto addNames = [] (const std::vector<std::unique_ptr<Slot>>& chain, juce::StringArray& names)
        {
            for (const auto& slot : chain)
                if (slot != nullptr)
                    names.add (slot->plugin);
        };
        for (std::size_t i = 0; i < tracks.size(); ++i)
        {
            const auto& t = *tracks[i];
            EngineNodeReport r;
            r.kind = t.isBus() ? "bus" : "track";
            r.track = (int) i;
            r.name = t.name;
            r.frozen = t.frozen;
            if (t.instrument != nullptr)
                r.plugins.add (t.instrument->plugin);
            addNames (t.chain, r.plugins);
            r.postFader = t.hasPostFader();
            r.freezable = ! t.isBus() && ! t.frozen && ! r.postFader && t.length() > 0 && (! r.plugins.isEmpty() || t.synth != nullptr);
            fill (t.engine, r);
            out.push_back (std::move (r));
        }
        EngineNodeReport master;
        master.kind = "master";
        master.name = "Master";
        addNames (masterChain, master.plugins);
        fill (engineStats.master, master);
        out.push_back (std::move (master));
        std::stable_sort (out.begin(), out.end(), [] (const EngineNodeReport& a, const EngineNodeReport& b)
        {
            return a.loadAverage != b.loadAverage ? a.loadAverage > b.loadAverage : a.loadPeak > b.loadPeak;
        });
        return out;
    }

    // Renders `track` through its clips/MIDI/automation/chain with chain latency trimmed from the front into a 32-bit float WAV
    // at `targetWav`, loads it via the audio pool, and marks the track frozen so playback and renders read the baked audio directly.
    bool freezeTrack (int track, const juce::File& targetWav, juce::String& error)
    {
        if (recording.load())
        {
            error = "Stop recording before freezing a track.";
            return false;
        }
        if (renderBusy.load())
        {
            error = "A render is running: wait for it or cancel it first.";
            return false;
        }
        if (targetWav == juce::File())
        {
            error = "No target file given for frozen audio.";
            return false;
        }
        {
            const juce::ScopedLock sl (lock);
            if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
            {
                error = "No track " + juce::String (track);
                return false;
            }
            auto& t = *tracks[(size_t) track];
            if (t.isBus())
            {
                error = "Cannot freeze a bus track.";
                return false;
            }
            if (t.frozen)
            {
                error = "Track '" + t.name + "' is already frozen.";
                return false;
            }
            if (t.hasPostFader())
            {
                error = "Track '" + t.name + "' has a post-fader plugin: freeze bakes the chain before the fader. Set it to pre-fader (set_plugin_point) or remove it first.";
                return false;
            }
            if (sampleRate <= 0.0)
            {
                error = "Nothing to freeze: no audio has been added.";
                return false;
            }
            const juce::int64 baseLength = t.length();
            if (baseLength <= 0)
            {
                error = "Track '" + t.name + "' has nothing to freeze.";
                return false;
            }
            const juce::int64 maxTail = (juce::int64) std::llround (1.0 * sampleRate);
            const juce::int64 renderLen = baseLength + maxTail;
            if (renderLen > (juce::int64) (limits::kRenderHours * 3600.0 * sampleRate)
                || renderLen > (juce::int64) std::numeric_limits<int>::max() - kBlockSize)
            {
                error = "Track '" + t.name + "' is too long to freeze.";
                return false;
            }
            if (! targetWav.getParentDirectory().createDirectory().wasOk())
            {
                error = "Cannot make the folder " + targetWav.getParentDirectory().getFullPathName();
                return false;
            }

            const int chainLat = t.latency();
            const OfflineScope offlineScope (*this);
            struct HeadStop
            {
                Session& session;
                ~HeadStop() { session.publishHead (0, false); }
            } headStop { *this };

            juce::AudioBuffer<float> rendered (2, (int) renderLen);
            rendered.clear();
            const juce::int64 totalInput = renderLen + (juce::int64) chainLat;
            juce::int64 lastNonSilent = baseLength - 1;
            constexpr float kSilenceThreshold = 1.0e-6f;

            for (juce::int64 start = 0; start < totalInput; start += kBlockSize)
            {
                const int n = (int) juce::jmin ((juce::int64) kBlockSize, totalInput - start);
                publishHead (start, true);
                runChain (t, start, n);

                const juce::int64 first = juce::jmax ((juce::int64) 0, (juce::int64) chainLat - start);
                const juce::int64 last = juce::jmin ((juce::int64) n, renderLen + (juce::int64) chainLat - start);
                if (last <= first)
                    continue;
                const int count = (int) (last - first);
                const int dstStart = (int) (start + first - (juce::int64) chainLat);
                for (int ch = 0; ch < 2; ++ch)
                {
                    const int srcCh = juce::jmin (ch, t.scratch.getNumChannels() - 1);
                    const float* src = t.scratch.getReadPointer (srcCh, (int) first);
                    float* dst = rendered.getWritePointer (ch, dstStart);
                    for (int i = 0; i < count; ++i)
                    {
                        const float v = std::isfinite (src[i]) ? src[i] : 0.0f;
                        dst[i] = v;
                        if (std::abs (v) > kSilenceThreshold)
                            lastNonSilent = juce::jmax (lastNonSilent, (juce::int64) (dstStart + i));
                    }
                }
            }

            const int finalLen = (int) juce::jlimit (baseLength, renderLen, lastNonSilent + 1);
            auto writer = makeWriter (targetWav, 32, error);
            if (writer == nullptr)
            {
                targetWav.deleteFile();
                return false;
            }
            if (! writer->writeFromAudioSampleBuffer (rendered, 0, finalLen))
            {
                writer.reset();
                targetWav.deleteFile();
                error = "Writing " + targetWav.getFileName() + " failed.";
                return false;
            }
            writer.reset();
            pool.erase (targetWav.getFullPathName());
        }

        auto pooled = loadPooled (targetWav, error);
        if (pooled == nullptr)
        {
            targetWav.deleteFile();
            return false;
        }

        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
        {
            error = "No track " + juce::String (track);
            return false;
        }
        auto& t = *tracks[(size_t) track];
        if (t.frozen)
        {
            error = "Track '" + t.name + "' is already frozen.";
            return false;
        }
        t.frozen = true;
        t.frozenFile = targetWav;
        t.frozenAudio = std::move (pooled);
        updateLatenciesLocked();
        clearDelayRingsLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
        return true;
    }

    // Restores `track` to live clip/MIDI/plugin processing while keeping its clips, automation and chain intact.
    bool unfreezeTrack (int track, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
        {
            error = "No track " + juce::String (track);
            return false;
        }
        auto& t = *tracks[(size_t) track];
        if (! t.frozen)
            return true;
        t.frozen = false;
        t.frozenAudio.reset();
        t.frozenFile = juce::File();
        updateLatenciesLocked();
        clearDelayRingsLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
        return true;
    }

    // The track a name or number means (a number, or a name in any case); -1 with the reason in `error`.
    int findTrack (const juce::var& which, juce::String& error) const
    {
        int i = -1;
        if (which.isString())
        {
            const auto s = which.toString().trim();
            if (s.isEmpty())
            {
                error = "Give 'track' (a track number from 0, or a track name).";
                return -1;
            }
            if (! s.containsOnly ("0123456789"))
            {
                for (int t = 0; t < (int) tracks.size(); ++t)
                    if (tracks[(size_t) t]->name.equalsIgnoreCase (s)) return t;
                error = "No track called '" + which.toString() + "'";
                return -1;
            }
            juce::int64 parsed = 0;
            for (int k = 0; k < s.length(); ++k)
            {
                const int d = (int) (s[k] - '0');
                if (parsed > (std::numeric_limits<int>::max() - d) / 10)
                {
                    error = "No track " + s + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
                    return -1;
                }
                parsed = parsed * 10 + d;
            }
            i = (int) parsed;
        }
        else if (which.isInt())
        {
            i = (int) which;
        }
        else if (which.isInt64())
        {
            const juce::int64 n = (juce::int64) which;
            if (n < 0 || n > (juce::int64) std::numeric_limits<int>::max())
            {
                error = "No track " + which.toString() + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
                return -1;
            }
            i = (int) n;
        }
        else if (which.isDouble())
        {
            const double d = (double) which;
            if (! std::isfinite (d) || std::trunc (d) != d)
            {
                error = "Track must be a whole number (from 0) or a track name.";
                return -1;
            }
            if (d < 0.0 || d > (double) std::numeric_limits<int>::max())
            {
                error = "No track " + which.toString() + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
                return -1;
            }
            i = (int) d;
        }
        else
        {
            error = "Track must be a track number (from 0) or a track name.";
            return -1;
        }
        if (juce::isPositiveAndBelow (i, (int) tracks.size())) return i;
        error = "No track " + juce::String (i) + " (there are " + juce::String ((int) tracks.size()) + ", numbered from 0)";
        return -1;
    }

    // ---- markers --------------------------------------------------------------------------------------------------------
    // Recording set-up of a track (Record.h). Under the lock; a refusal changes nothing and says why. Saved with the project, not undone.
    // In an active group whose arm link is on, every member is armed or disarmed together, unless `alone` (the window passes it when Alt is held).
    // This is the only arm setter, so the window and the server both link through it. Not undoable.
    bool setTrackArm (int track, bool on, juce::String& error, bool alone = false)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        bool changed = false;
        for (int m : linkedTracksLocked (track, alone, &TrackGroup::arm))
            if (tracks[(size_t) m]->armed != on)
            {
                tracks[(size_t) m]->armed = on;
                changed = true;
            }
        refreshMonitoringLocked();
        if (changed) { publishPlaybackSnapshotLocked(); dirty = true; bumpRevision(); }
        return true;
    }

    // `right` is -1 for a mono input (the left input is taken on both channels).
    bool setTrackInput (int track, int left, int right, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        if (left < 0) { error = "The left input must be 0 or more."; return false; }
        if (right < -1) { error = "The right input must be 0 or more, or -1 for a mono input."; return false; }
        auto& t = *tracks[(size_t) track];
        if (t.inputLeft != left || t.inputRight != right) { t.inputLeft = left; t.inputRight = right; dirty = true; bumpRevision(); }
        return true;
    }

    // Where a clip, a MIDI clip or a marker starts. A beat-locked one takes the beat of `newStart` (rounded to a tick) and its start is then
    // the tick's sample under the tempo map, so it is always what relockBeats gives. Every start change goes through here, so the lock
    // holds in every edit (move, trim, split, paste, duplicate, a marker's move).
    void placeStart (juce::int64& start, juce::int64& ticks, bool locked, juce::int64 newStart) const
    {
        if (! locked)
        {
            start = newStart;
            return;
        }
        ticks = beatsToTicks (tempo.samplesToBeats ((double) newStart));
        start = lockedSample (ticks);
    }

    // The sample a beat-locked start of `ticks` lands on under the session's tempo map.
    juce::int64 lockedSample (juce::int64 ticks) const
    {
        return lockedSampleUnder (tempo, ticks);
    }

    static juce::int64 lockedSampleUnder (const TempoMap& map, juce::int64 ticks)
    {
        const double s = map.beatsToSamples (ticksToBeats (ticks));
        return juce::jlimit ((juce::int64) 0, kMaxSafeSample, (juce::int64) std::llround (s));
    }

    // The beat a MIDI clip starts on under `map`: a beat-locked one's own, else the beat of its sample.
    static double midiClipStartBeat (const TempoMap& map, const MidiClip& mc)
    {
        return mc.beatLocked ? ticksToBeats (mc.beatTicks) : map.samplesToBeats ((double) mc.start);
    }

    // The length in samples, from the sample `start` on beat `startBeat`, of `beats` beats under `map`.
    static juce::int64 midiLengthUnder (const TempoMap& map, juce::int64 start, double startBeat, double beats)
    {
        const double end = map.beatsToSamples (startBeat + beats);
        return std::isfinite (end) ? juce::jlimit ((juce::int64) 1, kMaxSafeSample, (juce::int64) std::llround (end) - start) : (juce::int64) 1;
    }

    // The length of a MIDI clip in beats under `map`, the one its samples were made with. The samples are rounded, so of the beats that give
    // exactly this length the remembered ones come first, then a whole tick: a tempo change there and back gives the same length again.
    static double midiClipBeats (const TempoMap& map, const MidiClip& mc)
    {
        const double startBeat = midiClipStartBeat (map, mc);
        const auto gives = [&] (double beats) { return beats > 0.0 && midiLengthUnder (map, mc.start, startBeat, beats) == mc.length; };
        if (gives (mc.lengthBeats)) return mc.lengthBeats;
        const double beats = map.samplesToBeats ((double) mc.end()) - startBeat;
        const double onTick = ticksToBeats (beatsToTicks (beats));
        return gives (onTick) ? onTick : beats;
    }

    // One object that a tempo change moves or resizes: its kind ("clip", "midi_clip" or "marker"), its track (-1 for a marker), its index in
    // that list before the change, and its start in samples before and after. A MIDI clip has its length before and after too.
    struct BeatMove
    {
        juce::String kind;
        int track = -1;
        int index = 0;
        juce::int64 from = 0, to = 0;
        juce::String playlist {};   // the playlist the object is on, empty for the playing one (a frozen track refuses only those)
        juce::int64 fromLength = 0, toLength = 0;
    };

    // Moves every beat-locked start to where `map` puts its beat, and gives every MIDI clip, locked or not, the samples its length in beats
    // has there. Every tempo edit calls this inside its undo step, before `tempo` becomes `map`: the lengths are read under the old one. With
    // `apply` false it only lists the moves, so a dry run can report them. Markers are sorted again after they move.
    std::vector<BeatMove> relockBeats (const TempoMap& map, bool apply)
    {
        std::vector<BeatMove> moves;
        for (size_t t = 0; t < tracks.size(); ++t)
        {
            auto& tr = *tracks[t];
            // the playing clips, then each other playlist's (an entry of the playing one is empty, so it adds nothing)
            for (size_t pl = 0; pl <= tr.playlists.size(); ++pl)
            {
                const juce::String playlist = pl == 0 ? juce::String() : tr.playlists[pl - 1].name;
                auto& clips = pl == 0 ? tr.clips : tr.playlists[pl - 1].clips;
                auto& midiClips = pl == 0 ? tr.midiClips : tr.playlists[pl - 1].midiClips;
                for (size_t i = 0; i < clips.size(); ++i)
                {
                    auto& c = clips[i];
                    if (! c.beatLocked) continue;
                    const juce::int64 to = lockedSampleUnder (map, c.beatTicks);
                    if (to == c.start) continue;
                    moves.push_back ({ "clip", (int) t, (int) i, c.start, to, playlist });
                    if (apply) c.start = to;
                }
                for (size_t i = 0; i < midiClips.size(); ++i)
                {
                    auto& mc = midiClips[i];
                    const juce::int64 to = mc.beatLocked ? lockedSampleUnder (map, mc.beatTicks) : mc.start;
                    const double beats = mc.length > 0 ? midiClipBeats (tempo, mc) : 0.0;
                    const double startBeat = mc.beatLocked ? ticksToBeats (mc.beatTicks) : map.samplesToBeats ((double) to);
                    const juce::int64 length = mc.length > 0 ? midiLengthUnder (map, to, startBeat, beats) : mc.length;
                    if (apply) mc.lengthBeats = beats;
                    if (to == mc.start && length == mc.length) continue;
                    moves.push_back ({ "midi_clip", (int) t, (int) i, mc.start, to, playlist, mc.length, length });
                    if (apply)
                    {
                        mc.start = to;
                        mc.length = length;
                    }
                }
            }
        }
        for (size_t i = 0; i < markers.size(); ++i)
        {
            auto& m = markers[i];
            if (! m.beatLocked) continue;
            const juce::int64 to = lockedSampleUnder (map, m.beatTicks);
            if (to == m.start) continue;
            moves.push_back ({ "marker", -1, (int) i, m.start, to });
            if (apply) m.start = to;
        }
        if (apply && ! moves.empty())
            std::stable_sort (markers.begin(), markers.end(), [] (const Marker& a, const Marker& b) { return a.start < b.start; });
        return moves;
    }

    // Whether some clip is time-stretched: such a project is written as version 6 (an older reader would play the unstretched file).
    // Every playlist's clips count too: a stretched clip on a playlist that does not play is still in the project.
    bool anyStretched() const
    {
        for (const auto& t : tracks)
        {
            for (const auto& c : t->clips)
                if (c.isStretched()) return true;
            for (const auto& p : t->playlists)
                for (const auto& c : p.clips)
                    if (c.isStretched()) return true;
        }
        return false;
    }

    // Whether any track has a playlist of its own: such a project is written as version 7 (a version 6 reader would not see the playlists).
    bool anyPlaylists() const
    {
        for (const auto& t : tracks)
            if (! t->playlists.empty()) return true;
        return false;
    }

    // Whether any track is solo-isolated or solo-safe: such a project is written as version 10 (a version 9 reader would silence the isolated).
    bool anySoloFlags() const
    {
        for (const auto& t : tracks)
            if (t->soloIsolate || t->soloSafe) return true;
        return false;
    }

    // Whether a track or a mixer scene's strip has a width other than 1: such a project is written as version 13 (a version 12 reader
    // would play it as it is, and so would drop the width).
    // Whether a MIDI clip holds a controller; `newerKinds`: one that is no control change and no pitch bend (version 16: a version 15 reader
    // would take it for controller 0).
    bool anyControllers (bool newerKinds = false) const
    {
        const auto has = [newerKinds] (const std::vector<MidiClip>& clips)
        {
            for (const auto& mc : clips)
                for (const auto& c : mc.controllers)
                    if (! newerKinds || (c.kind != MidiController::Kind::Cc && c.kind != MidiController::Kind::Bend)) return true;
            return false;
        };
        for (const auto& t : tracks)
        {
            if (has (t->midiClips)) return true;
            for (const auto& p : t->playlists)
                if (has (p.midiClips)) return true;
        }
        return false;
    }

    bool anyWidth() const
    {
        for (const auto& t : tracks)
            if (t->width != 1.0f) return true;
        for (const auto& s : scenes)
            for (const auto& strip : s->strips)
                if (strip.width != 1.0f) return true;
        return false;
    }

    // Whether any scene holds the place of a track it does not record: such a project is written as version 15.
    bool anyAbsentStrip() const
    {
        for (const auto& s : scenes)
            if (s->recordedCount() != (int) s->strips.size()) return true;
        return false;
    }

    // Whether any track's mute leaves its pre-fader sends: such a project is written as version 12 (a version 11 reader would silence them).
    bool anyMuteKeepsPreSends() const
    {
        for (const auto& t : tracks)
            if (! t->mutePreSends) return true;
        return false;
    }

    // Whether any slot is post-fader: such a project is written as version 11 (a version 10 reader would run it before the fader).
    bool anyPostFader() const
    {
        for (const auto& t : tracks)
            if (t->hasPostFader()) return true;
        return false;
    }

    // Whether any clip, playing or not, has region effects: such a project is written as version 8 (a version 7 reader would play the
    // rendered file and lose the chain that made it).
    bool anyEffects() const
    {
        for (const auto& t : tracks)
            for (const auto* clipList : t->clipLists())
                for (const auto& c : *clipList)
                    if (! c.fx.empty()) return true;
        return false;
    }

    // Whether any clip, MIDI clip or marker is beat-locked: such a project is written as version 5 (a version 4 reader would place it in samples).
    bool anyBeatLocked() const
    {
        for (const auto& t : tracks)
        {
            for (const auto& c : t->clips)
                if (c.beatLocked) return true;
            for (const auto& mc : t->midiClips)
                if (mc.beatLocked) return true;
            for (const auto& p : t->playlists)
            {
                for (const auto& c : p.clips)
                    if (c.beatLocked) return true;
                for (const auto& mc : p.midiClips)
                    if (mc.beatLocked) return true;
            }
        }
        for (const auto& m : markers)
            if (m.beatLocked) return true;
        return false;
    }

    // Adds a marker, kept sorted. Returns its index. A beat-locked marker keeps the beat its position is on.
    int addMarker (const juce::String& markerName, juce::int64 sample, bool beatLocked = false)
    {
        const juce::ScopedLock sl (lock);
        Marker m { markerName, 0 };
        placeStart (m.start, m.beatTicks, beatLocked, juce::jmax ((juce::int64) 0, sample));
        m.beatLocked = beatLocked;
        auto at = std::upper_bound (markers.begin(), markers.end(), m.start, [] (juce::int64 s, const Marker& o) { return s < o.start; });
        const int index = (int) (at - markers.begin());
        markers.insert (at, std::move (m));
        dirty = true;
        bumpRevision();
        return index;
    }

    bool removeMarker (int index, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) markers.size())) { error = "No marker " + juce::String (index); return false; }
        markers.erase (markers.begin() + index);
        dirty = true;
        bumpRevision();
        return true;
    }

    // `movedTo` is the marker's place in the sorted list afterwards.
    bool moveMarker (int index, juce::int64 sample, juce::String& error, int* movedTo = nullptr)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) markers.size())) { error = "No marker " + juce::String (index); return false; }
        Marker m = markers[(size_t) index];
        markers.erase (markers.begin() + index);
        placeStart (m.start, m.beatTicks, m.beatLocked, juce::jmax ((juce::int64) 0, sample));
        auto at = std::upper_bound (markers.begin(), markers.end(), m.start, [] (juce::int64 s, const Marker& o) { return s < o.start; });
        if (movedTo != nullptr) *movedTo = (int) (at - markers.begin());
        markers.insert (at, std::move (m));
        dirty = true;
        bumpRevision();
        return true;
    }

    static juce::String frozenTrackError (const Track& t)
    {
        return "Track '" + t.name + "' is frozen: unfreeze track to edit plugins.";
    }

    // ---- chains ---------------------------------------------------------------------------------------------------------
    // Puts a new plugin (its own defaults) in the chain at `position` (-1 = the end), before the fader or after it.
    // `sidechainTrack` (-1 = none) is checked before the slot is inserted, so a refused one leaves the chain, undo and the dirty flag as they were.
    bool addPlugin (int track, const juce::String& query, int position, juce::String& error, bool postFader = false, int sidechainTrack = -1)
    {
        double snapRate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
            if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
            snapRate = sampleRate;
        }
        const auto exact = catalog.resolve (query, error);
        if (exact.isEmpty()) return false;
        auto slot = makeSlot (exact, nullptr, error, snapRate);
        if (slot == nullptr) return false;
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
        {
            if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
            error = "No track " + juce::String (track);
            return false;
        }
        if (tracks[(size_t) track]->frozen)
        {
            if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
            error = frozenTrackError (*tracks[(size_t) track]);
            return false;
        }
        if (sidechainTrack >= 0)
        {
            const bool routable = canSidechainTrack (track, sidechainTrack, error) && sidechainInputOk (*slot, sidechainTrack, error);
            if (! routable)
            {
                if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
                return false;
            }
        }
        auto& chain = tracks[(size_t) track]->chain;
        position = position < 0 || position > (int) chain.size() ? (int) chain.size() : position;
        slot->postFader = postFader;
        slot->sidechainTrack = sidechainTrack;
        chain.insert (chain.begin() + position, std::move (slot));
        remapAutomationOnInsert (*tracks[(size_t) track], position);
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool removePlugin (int track, int slot, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        auto& trk = *tracks[(size_t) track];
        if (trk.frozen) { error = frozenTrackError (trk); return false; }
        auto& chain = trk.chain;
        if (! juce::isPositiveAndBelow (slot, (int) chain.size())) { error = "No plugin " + juce::String (slot) + " on that track"; return false; }
        if (chain[(size_t) slot]->instance != nullptr) chain[(size_t) slot]->instance->setPlayHead (nullptr);
        chain.erase (chain.begin() + slot);
        remapAutomationOnRemove (trk, slot);
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool movePlugin (int track, int from, int to, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        auto& trk = *tracks[(size_t) track];
        if (trk.frozen) { error = frozenTrackError (trk); return false; }
        auto& chain = trk.chain;
        if (! juce::isPositiveAndBelow (from, (int) chain.size()) || ! juce::isPositiveAndBelow (to, (int) chain.size())) { error = "No such place in the chain"; return false; }
        auto moved = std::move (chain[(size_t) from]);
        chain.erase (chain.begin() + from);
        chain.insert (chain.begin() + to, std::move (moved));
        remapAutomationOnMove (trk, from, to);
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
        return true;
    }

    bool setBypass (int track, int slot, bool bypass, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (auto* s = slotAt (track, slot, error))
        {
            if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
            s->bypass = bypass;
            updateLatenciesLocked();
            dirty = true;
            return true;
        }
        return false;
    }

    // Which side of the fader a track's or bus's slot runs on. The chain keeps its order and slot numbers; the total latency is unchanged.
    bool setPluginPoint (int track, int slot, bool postFader, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (auto* s = slotAt (track, slot, error))
        {
            if (s->postFader == postFader)
                return true;
            if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
            s->postFader = postFader;
            updateLatenciesLocked();   // sizes the post-fader buffer for the slot's channels
            dirty = true;
            return true;
        }
        return false;
    }

    // Sets per-slot wet/dry mix (0.0 = dry, 1.0 = wet).
    // track >= 0: track chain; track == -1: monitor chain (does not dirty project); track == -2: master chain.
    bool setPluginWet (int track, int slot, float wet, juce::String& error)
    {
        if (! std::isfinite (wet))
        {
            error = "Wet must be a finite number (0..1).";
            return false;
        }
        wet = juce::jlimit (0.0f, 1.0f, wet);
        const juce::ScopedLock sl (lock);
        if (track == -1)
        {
            if (auto* s = monitorSlotAt (slot, error))
            {
                s->wet = wet;
                bumpRevision();
                return true;
            }
            return false;
        }
        if (track == -2)
        {
            if (auto* s = masterSlot (slot, error))
            {
                s->wet = wet;
                dirty = true;
                bumpRevision();
                return true;
            }
            return false;
        }
        if (auto* s = slotAt (track, slot, error))
        {
            if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
            s->wet = wet;
            dirty = true;
            bumpRevision();
            return true;
        }
        return false;
    }

    // Replaces the chain with new plugins (their defaults), in this order. All names are checked first: a wrong one changes nothing.
    bool setChain (int track, const juce::StringArray& plugins, juce::String& error)
    {
        double snapRate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
            if (tracks[(size_t) track]->frozen) { error = frozenTrackError (*tracks[(size_t) track]); return false; }
            snapRate = sampleRate;
        }
        std::vector<std::unique_ptr<Slot>> fresh;
        auto releaseFresh = [&fresh]
        {
            for (auto& s : fresh)
                if (s->instance != nullptr) { s->instance->releaseResources(); s->instance->setPlayHead (nullptr); }
        };
        for (const auto& p : plugins)
        {
            const auto exact = catalog.resolve (p, error);
            if (exact.isEmpty()) { releaseFresh(); return false; }
            auto slot = makeSlot (exact, nullptr, error, snapRate);
            if (slot == nullptr) { releaseFresh(); return false; }
            fresh.push_back (std::move (slot));
        }
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
        {
            releaseFresh();
            error = "No track " + juce::String (track);
            return false;
        }
        if (tracks[(size_t) track]->frozen)
        {
            releaseFresh();
            error = frozenTrackError (*tracks[(size_t) track]);
            return false;
        }
        auto& trk = *tracks[(size_t) track];
        auto& chain = trk.chain;
        for (auto& s : chain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        chain = std::move (fresh);
        clearPluginAutomation (trk);
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    // Gives each of `to` the same chain as `from`, with the same settings (a copy of every plugin's state) and the same sidechain sources.
    // A source that a target cannot be keyed from (the target itself, or a loop) is left off there, with a line in `dropped`.
    bool copyChain (int from, const std::vector<int>& to, juce::String& error, juce::StringArray* dropped = nullptr)
    {
        struct Snap { juce::String plugin; bool bypass = false; bool postFader = false; float wet = 1.0f; int sidechainTrack = -1; juce::MemoryBlock state; };
        std::vector<Snap> chainSnap;
        std::vector<int> targets;
        double snapRate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            if (! juce::isPositiveAndBelow (from, (int) tracks.size())) { error = "No track " + juce::String (from); return false; }
            for (int t : to)
            {
                if (! juce::isPositiveAndBelow (t, (int) tracks.size())) { error = "No track " + juce::String (t); return false; }
                if (t != from && tracks[(size_t) t]->frozen) { error = frozenTrackError (*tracks[(size_t) t]); return false; }
                if (t != from && std::find (targets.begin(), targets.end(), t) == targets.end())
                    targets.push_back (t);
            }
            snapRate = sampleRate;
            chainSnap.reserve (tracks[(size_t) from]->chain.size());
            for (auto& s : tracks[(size_t) from]->chain)
                chainSnap.push_back ({ s->plugin, s->bypass, s->postFader, s->wet, s->sidechainTrack, stateOf (*s) });
        }

        // Every new chain is built outside `lock` so plugin creation does not silence the audio callback:
        // a plugin that cannot be made leaves all the targets as they were.
        std::vector<std::pair<int, std::vector<std::unique_ptr<Slot>>>> built;
        auto releaseBuilt = [] (std::vector<std::unique_ptr<Slot>>& slots)
        {
            for (auto& s : slots)
                if (s->instance != nullptr) { s->instance->releaseResources(); s->instance->setPlayHead (nullptr); }
        };
        for (int t : targets)
        {
            std::vector<std::unique_ptr<Slot>> fresh;
            fresh.reserve (chainSnap.size());
            for (const auto& item : chainSnap)
            {
                auto slot = makeSlot (item.plugin, &item.state, error, snapRate);
                if (slot == nullptr)
                {
                    releaseBuilt (fresh);
                    for (auto& b : built)
                        releaseBuilt (b.second);
                    return false;
                }
                slot->bypass = item.bypass;
                slot->postFader = item.postFader;
                slot->wet = item.wet;
                fresh.push_back (std::move (slot));
            }
            built.emplace_back (t, std::move (fresh));
        }

        const juce::ScopedLock sl (lock);
        for (auto& b : built)
        {
            if (! juce::isPositiveAndBelow (b.first, (int) tracks.size()))
            {
                for (auto& item : built)
                    releaseBuilt (item.second);
                error = "No track " + juce::String (b.first);
                return false;
            }
            if (tracks[(size_t) b.first]->frozen)
            {
                for (auto& item : built)
                    releaseBuilt (item.second);
                error = frozenTrackError (*tracks[(size_t) b.first]);
                return false;
            }
        }
        for (auto& b : built)
        {
            auto& trk = *tracks[(size_t) b.first];
            releaseBuilt (trk.chain);
            trk.chain = std::move (b.second);
            clearPluginAutomation (trk);
        }
        // only now, one by one: a loop can come from the chains that replaced the old ones and from the sources set just before
        for (const auto& b : built)
        {
            auto& trk = *tracks[(size_t) b.first];
            for (size_t i = 0; i < trk.chain.size() && i < chainSnap.size(); ++i)
            {
                const int source = chainSnap[i].sidechainTrack;
                juce::String why;
                if (source < 0)
                    continue;
                if (canSidechainTrack (b.first, source, why))
                    trk.chain[i]->sidechainTrack = source;
                else if (dropped != nullptr)
                    dropped->add ("Track '" + trk.name + "', slot " + juce::String ((int) i) + " (" + trk.chain[i]->plugin + "): " + why);
            }
        }
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    Slot* slotAt (int track, int slot, juce::String& error) const
    {
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return nullptr; }
        auto& chain = tracks[(size_t) track]->chain;
        if (! juce::isPositiveAndBelow (slot, (int) chain.size())) { error = "No plugin " + juce::String (slot) + " on track " + juce::String (track); return nullptr; }
        return chain[(size_t) slot].get();
    }

    Slot* instrumentSlot (int track, juce::String& error) const
    {
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return nullptr; }
        auto* inst = tracks[(size_t) track]->instrument.get();
        if (inst == nullptr) { error = "No instrument on track " + juce::String (track); return nullptr; }
        return inst;
    }

    // The automation of the instrument it replaces goes with that instrument; `lanesRemoved` says how many lanes that was.
    bool setTrackInstrument (int track, const juce::String& query, juce::String& error,
                             const std::function<void()>& onBeforeReplace = {}, int* lanesRemoved = nullptr)
    {
        double snapRate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
            auto& trk = *tracks[(size_t) track];
            if (trk.isBus()) { error = "Cannot set an instrument on a bus track."; return false; }
            if (trk.frozen) { error = frozenTrackError (trk); return false; }
            snapRate = sampleRate;
        }
        const auto exact = catalog.resolve (query, error);
        if (exact.isEmpty()) return false;
        auto slot = makeSlot (exact, nullptr, error, snapRate);
        if (slot == nullptr) return false;
        if (onBeforeReplace)
            onBeforeReplace();
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size()))
        {
            if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
            error = "No track " + juce::String (track);
            return false;
        }
        auto& trk = *tracks[(size_t) track];
        if (trk.isBus())
        {
            if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
            error = "Cannot set an instrument on a bus track.";
            return false;
        }
        if (trk.frozen)
        {
            if (slot->instance != nullptr) { slot->instance->releaseResources(); slot->instance->setPlayHead (nullptr); }
            error = frozenTrackError (trk);
            return false;
        }
        if (trk.instrument != nullptr && trk.instrument->instance != nullptr)
            trk.instrument->instance->setPlayHead (nullptr);
        trk.instrument = std::move (slot);
        const int removed = clearInstrumentAutomation (trk);
        if (lanesRemoved != nullptr) *lanesRemoved = removed;
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool removeTrackInstrument (int track, juce::String& error, int* lanesRemoved = nullptr)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        auto& trk = *tracks[(size_t) track];
        if (trk.frozen) { error = frozenTrackError (trk); return false; }
        if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
        if (trk.instrument->instance != nullptr)
            trk.instrument->instance->setPlayHead (nullptr);
        trk.instrument.reset();
        const int removed = clearInstrumentAutomation (trk);
        if (lanesRemoved != nullptr) *lanesRemoved = removed;
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    bool bypassTrackInstrument (int track, bool bypass, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (track, (int) tracks.size())) { error = "No track " + juce::String (track); return false; }
        auto& trk = *tracks[(size_t) track];
        if (trk.frozen) { error = frozenTrackError (trk); return false; }
        if (trk.instrument == nullptr) { error = "No instrument on track " + juce::String (track); return false; }
        trk.instrument->bypass = bypass;
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        return true;
    }

    // ---- master bus FX chain --------------------------------------------------------------------------------------------
    bool addMasterPlugin (const juce::String& query, int position, juce::String& error)
    {
        double snapRate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            snapRate = sampleRate;
        }
        const auto exact = catalog.resolve (query, error);
        if (exact.isEmpty()) return false;
        auto slot = makeSlot (exact, nullptr, error, snapRate);
        if (slot == nullptr) return false;
        const juce::ScopedLock sl (lock);
        position = position < 0 || position > (int) masterChain.size() ? (int) masterChain.size() : position;
        masterChain.insert (masterChain.begin() + position, std::move (slot));
        updateLatenciesLocked();
        dirty = true;
        return true;
    }

    bool removeMasterPlugin (int index, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) { error = "No master plugin " + juce::String (index); return false; }
        if (masterChain[(size_t) index]->instance != nullptr) masterChain[(size_t) index]->instance->setPlayHead (nullptr);
        masterChain.erase (masterChain.begin() + index);
        updateLatenciesLocked();
        dirty = true;
        return true;
    }

    bool moveMasterPlugin (int from, int to, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (from, (int) masterChain.size()) || ! juce::isPositiveAndBelow (to, (int) masterChain.size()))
        { error = "No master plugin " + juce::String (juce::isPositiveAndBelow (from, (int) masterChain.size()) ? to : from); return false; }
        auto slot = std::move (masterChain[(size_t) from]);
        masterChain.erase (masterChain.begin() + from);
        masterChain.insert (masterChain.begin() + to, std::move (slot));
        dirty = true;
        bumpRevision();
        return true;
    }

    bool bypassMasterPlugin (int index, bool bypass, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) { error = "No master plugin " + juce::String (index); return false; }
        masterChain[(size_t) index]->bypass = bypass;
        dirty = true;
        bumpRevision();
        return true;
    }

    bool setMasterChain (const juce::StringArray& plugins, juce::String& error)
    {
        double snapRate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            snapRate = sampleRate;
        }
        std::vector<std::unique_ptr<Slot>> fresh;
        auto releaseFresh = [&fresh]
        {
            for (auto& s : fresh)
                if (s->instance != nullptr) { s->instance->releaseResources(); s->instance->setPlayHead (nullptr); }
        };
        for (const auto& p : plugins)
        {
            const auto exact = catalog.resolve (p, error);
            if (exact.isEmpty()) { releaseFresh(); return false; }
            auto slot = makeSlot (exact, nullptr, error, snapRate);
            if (slot == nullptr) { releaseFresh(); return false; }
            fresh.push_back (std::move (slot));
        }
        const juce::ScopedLock sl (lock);
        for (auto& s : masterChain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        masterChain = std::move (fresh);
        updateLatenciesLocked();
        dirty = true;
        return true;
    }

    Slot* masterSlot (int index) const
    {
        if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) return nullptr;
        return masterChain[(size_t) index].get();
    }

    Slot* masterSlot (int index, juce::String& error) const
    {
        if (! juce::isPositiveAndBelow (index, (int) masterChain.size())) { error = "No master plugin " + juce::String (index); return nullptr; }
        return masterChain[(size_t) index].get();
    }

    int masterLatencyLocked() const
    {
        int sum = 0;
        for (const auto& s : masterChain) sum += s->latency();
        return juce::jmax (0, sum);
    }

    int masterLatency() const
    {
        const juce::ScopedLock sl (lock);
        return masterLatencyLocked();
    }

    // ---- time -----------------------------------------------------------------------------------------------------------
    // ---- the monitor chain ----------------------------------------------------------------------------------------------
    // Puts a plugin in the monitor chain at `position` (-1 = the end). Message thread only: the plugin is made here.
    bool addMonitorPlugin (const juce::String& query, int position, juce::String& error)
    {
        const auto exact = catalog.resolve (query, error);
        if (exact.isEmpty()) return false;
        auto slot = makeSlot (exact, nullptr, error, 0.0, false);
        if (slot == nullptr) return false;
        const juce::ScopedLock sl (lock);
        position = position < 0 || position > (int) monitor.size() ? (int) monitor.size() : position;
        monitor.insert (monitor.begin() + position, std::move (slot));
        bumpRevision();
        return true;
    }

    bool removeMonitorPlugin (int index, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) monitor.size())) { error = "No monitor plugin " + juce::String (index); return false; }
        if (monitor[(size_t) index]->instance != nullptr) monitor[(size_t) index]->instance->setPlayHead (nullptr);
        monitor.erase (monitor.begin() + index);
        bumpRevision();
        return true;
    }

    // The monitor plugin at `index` (message thread: the chain changes only there).
    Slot* monitorSlotAt (int index, juce::String& error) const
    {
        if (! juce::isPositiveAndBelow (index, (int) monitor.size())) { error = "No monitor plugin " + juce::String (index); return nullptr; }
        return monitor[(size_t) index].get();
    }

    // Moves a plugin of the monitor chain to another place in it.
    bool moveMonitorPlugin (int from, int to, juce::String& error)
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

    // Bypasses one plugin of the monitor chain (its own flag, saved in monitor.xml).
    bool setMonitorPluginBypass (int index, bool bypass, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        if (! juce::isPositiveAndBelow (index, (int) monitor.size())) { error = "No monitor plugin " + juce::String (index); return false; }
        monitor[(size_t) index]->bypass = bypass;
        bumpRevision();
        return true;
    }

    // Bypasses the whole monitor chain. It does not dirty the project: the chain is not part of it.
    void setMonitorBypass (bool bypass)
    {
        monitorBypass = bypass;
        bumpRevision();
    }

    // The latency the monitor path adds (a bypassed plugin or chain adds none). The takes are not moved by it: see Record.h.
    int monitorLatency() const
    {
        const juce::ScopedLock sl (lock);
        if (monitorBypass) return 0;
        int sum = 0;
        for (auto& s : monitor) sum += s->latency();
        return sum;
    }

    // Runs the monitor chain in place over one playback block of any length (cut into kBlockSize pieces). The audio callback calls it after
    // processBlock and nowhere else. If the lock is busy the block is left as it is; a bypassed or empty chain does nothing.
    // The plugins are never handed the device's buffer: each block is copied into monitorScratch (two channels at least, so a stereo plugin
    // always has its two, and zeros where the device has none) and copied back for the channels the device has.
    void processMonitor (juce::AudioBuffer<float>& out)
    {
        const int n = out.getNumSamples();
        const int copied = juce::jmin (out.getNumChannels(), kMaxMonitorChannels);
        if (monitorBypass || n <= 0 || copied <= 0)
            return;
        const juce::ScopedTryLock sl (lock);
        if (! sl.isLocked())
            return;
        bool active = false;
        for (auto& s : monitor)
            active = active || (s->instance != nullptr && ! s->bypass);
        if (! active)
            return;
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
            for (int ch = 0; ch < copied; ++ch)
                out.copyFrom (ch, start, monitorScratch, ch, 0, count);
        }
    }

    // The monitor chain in its own file: the plugins' names, their bypass flags and each one's settings (a plugin that is not installed keeps
    // its saved settings). The chain's own bypass is saved too. Message thread.
    bool saveMonitor (const juce::File& file, juce::String& error)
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

    // What a monitor chain file holds, read without making a plugin. A missing file is an empty chain; false when the file is no monitor chain, or a newer one.
    struct SavedMonitorPlugin { juce::String plugin; bool bypass = false; float wet = 1.0f; juce::MemoryBlock state; };
    static bool readMonitorFile (const juce::File& file, std::vector<SavedMonitorPlugin>& plugins, bool& bypassed, juce::String& error)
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

    // Replaces the monitor chain with the one in `file`. A plugin that cannot be made stays as a slot with its saved settings and a line in
    // `problems`. A missing file means an empty chain. Returns false (the chain unchanged) when the file is not a monitor chain, or is newer.
    bool loadMonitor (const juce::File& file, juce::StringArray& problems)
    {
        if (! file.existsAsFile())
        {
            const juce::ScopedLock sl (lock);
            for (auto& s : monitor)
                if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
            monitor.clear();
            bumpRevision();
            return true;
        }
        std::vector<SavedMonitorPlugin> saved;
        bool bypassed = false;
        if (juce::String error; ! readMonitorFile (file, saved, bypassed, error)) { problems.add (error); return false; }

        std::vector<std::unique_ptr<Slot>> fresh;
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
            fresh.push_back (std::move (slot));
        }
        const juce::ScopedLock sl (lock);
        for (auto& s : monitor)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        monitor = std::move (fresh);
        monitorBypass = bypassed;
        bumpRevision();
        return true;
    }

    // The end of the last clip of any track (and of the tails the chains do not count): what the window plays to.
    juce::int64 length() const
    {
        juce::int64 n = 0;
        for (auto& t : tracks) n = juce::jmax (n, t->length());
        return n;
    }
    juce::int64 endOfAudio() const { return length(); }
    // Message thread (the audio thread reads cachedMaxLatency, kept by updateLatenciesLocked).
    int maxLatency() const
    {
        std::vector<int> order, inLat, outLat;
        computeRoutingLocked (order, inLat, outLat);
        int m = 0;
        for (int lat : outLat) m = juce::jmax (m, lat);
        return m;
    }

    // Whether the track is heard: not muted, and (when anything is soloed) soloed or solo-isolated.
    static bool audible (const Track& t, bool anySolo)
    {
        return ! t.mute && (! anySolo || t.solo || t.soloIsolate);
    }
    bool audible (const Track& t) const
    {
        bool anySolo = false;
        for (auto& o : tracks) anySolo = anySolo || o->solo;
        return audible (t, anySolo);
    }

    // The gains of a balance pan: the far side is attenuated, the near side is untouched (so the centre is unity and a track is never
    // louder for being panned). pan -1 is hard left: nothing in the right.
    static void panGains (float pan, float& left, float& right)
    {
        pan = juce::jlimit (-1.0f, 1.0f, pan);
        left = pan > 0.0f ? 1.0f - pan : 1.0f;
        right = pan < 0.0f ? 1.0f + pan : 1.0f;
    }

    // The stereo width (mid and side: the mid is kept, the side is scaled by width) as the gains of the two inputs in each output:
    // left' = same * left + cross * right, right' = cross * left + same * right. Width 1 is the identity (1, 0), 0 is mono (0.5, 0.5),
    // -1 swaps the channels (0, 1). Applied before the fader, so the pre-fader sends, which read the chain's output, never hear it.
    static void widthGains (float width, float& same, float& cross)
    {
        width = juce::jlimit (-1.0f, 1.0f, width);
        same = 0.5f * (1.0f + width);
        cross = 0.5f * (1.0f - width);
    }

    // ---- layers (F3) ----------------------------------------------------------------------------------------------------------
    // A clip that plays: not muted, with audio, and a length. Only these cover a clip, or are covered by one.
    static bool clipPlays (const Clip& c)
    {
        return ! c.mute && c.audio != nullptr && c.length > 0;
    }

    // Whether clip u (index ui) is on top of clip c (index ci): a higher layer, or the same layer and a later index in the track.
    static bool isUpperOf (const Clip& u, size_t ui, const Clip& c, size_t ci)
    {
        return u.layer > c.layer || (u.layer == c.layer && ui > ci);
    }

    // The length of an edge's fade in layered mode: the clip's own fade or the crossfade, whichever is longer, at most half the clip so the
    // two edges never meet. Zero is no fade.
    static juce::int64 edgeLength (juce::int64 fade, int crossfadeSamples, juce::int64 length)
    {
        return juce::jmin (juce::jmax ((juce::int64) crossfadeSamples, fade), length / 2);
    }

    // The share of a lower clip that the upper clip u lets through at timeline sample s: cos (pi/2 * p / r) over u's start edge, 0 under u,
    // cos (pi/2 * (len - p) / r) over its end edge, and 1 outside u. Paired with u's own sin edge (sin^2 + cos^2 = 1) the crossfade keeps
    // the power. A zero-length edge has no ramp, so there is no division by it.
    static float coverAt (const Clip& u, juce::int64 s, int crossfadeSamples)
    {
        const juce::int64 p = s - u.start;
        if (p < 0 || p >= u.length)
            return 1.0f;
        const juce::int64 rIn = edgeLength (u.fadeIn, crossfadeSamples, u.length);
        const juce::int64 rOut = edgeLength (u.fadeOut, crossfadeSamples, u.length);
        if (p < rIn)
            return (float) std::cos (juce::MathConstants<double>::halfPi * (double) p / (double) rIn);
        const juce::int64 remaining = u.length - p;
        if (remaining < rOut)
            return (float) std::cos (juce::MathConstants<double>::halfPi * (double) remaining / (double) rOut);
        return 0.0f;
    }

    // The clip gain line in dB at source sample `at`: linear in dB between the points, held flat before the first and after the last. The
    // points are sorted by `at`; with none the line is 0 dB. The arrangement draws the same line this returns.
    static float gainLineDbAt (const std::vector<ClipGainPoint>& pts, juce::int64 at)
    {
        if (pts.empty())
            return 0.0f;
        if (at <= pts.front().at)
            return pts.front().db;
        if (at >= pts.back().at)
            return pts.back().db;
        const auto next = std::upper_bound (pts.begin(), pts.end(), at,
                                            [] (juce::int64 a, const ClipGainPoint& p) { return a < p.at; });
        const auto& a = *(next - 1);
        const auto& b = *next;
        const double t = (double) (at - a.at) / (double) (b.at - a.at);
        return (float) (a.db + t * (b.db - a.db));
    }

    // The same line as linear gain, as the mix multiplies it in.
    static float gainLineAt (const std::vector<ClipGainPoint>& pts, juce::int64 at)
    {
        return pts.empty() ? 1.0f : juce::Decibels::decibelsToGain (gainLineDbAt (pts, at), -100.0f);
    }

    // The edges of clip ci that sit over a lower clip: a lower clip sounds inside the edge's fade region. Such an edge fades with
    // sin (pi/2 * p / r), the complement of the lower clip's cover, in place of its linear fade. in = the start edge, out = the end edge.
    struct Edges
    {
        bool in = false, out = false;
        juce::int64 rIn = 0, rOut = 0;
    };

    static Edges edgesOf (const std::vector<Clip>& clips, size_t ci, int crossfadeSamples)
    {
        const Clip& c = clips[ci];
        Edges e;
        e.rIn = edgeLength (c.fadeIn, crossfadeSamples, c.length);
        e.rOut = edgeLength (c.fadeOut, crossfadeSamples, c.length);
        for (size_t j = 0; j < clips.size(); ++j)
        {
            const Clip& l = clips[j];
            if (j == ci || ! clipPlays (l) || isUpperOf (l, j, c, ci))
                continue;
            if (e.rIn > 0 && l.start < c.start + e.rIn && l.end() > c.start)
                e.in = true;
            if (e.rOut > 0 && l.start < c.end() && l.end() > c.end() - e.rOut)
                e.out = true;
        }
        return e;
    }

    // The uppers of one clip that a block is checked against come from a fixed list of this size; more than this are looked up per sample.
    static constexpr size_t kMaxCover = 16;

    // A clip mixed sample by sample, for a clip with a gain line, an upper clip over it in this block, or a sin edge over a lower clip. The
    // arithmetic is the fast path's (gain, then the fades) with the cover and the gain line multiplied in. No allocation, no lock, no IO.
    static void mixClipPerSample (const std::vector<Clip>& clips, size_t ci, juce::int64 start, juce::int64 from, juce::int64 to,
                                  juce::int64 sFrom, juce::int64 sTo, float gain, bool layered, int crossfadeSamples,
                                  const Edges& edges, juce::AudioBuffer<float>& dest, int channels)
    {
        const Clip& c = clips[ci];
        const auto& src = *c.audio;
        const int srcChannels = src.getNumChannels();
        std::array<size_t, kMaxCover> upper {};
        int count = 0;
        bool scanAll = false;
        if (layered)
            for (size_t j = 0; j < clips.size(); ++j)
            {
                const Clip& u = clips[j];
                if (j == ci || ! clipPlays (u) || ! isUpperOf (u, j, c, ci) || u.end() <= from || u.start >= to)
                    continue;
                if (count < (int) kMaxCover)
                    upper[(size_t) count++] = j;
                else
                    scanAll = true;
            }
        const double halfPi = juce::MathConstants<double>::halfPi;
        for (juce::int64 s = sFrom; s < sTo; ++s)
        {
            const juce::int64 local = s - c.start;
            const juce::int64 index = c.offset + local;
            const juce::int64 remaining = c.length - local;
            float env = gain * gainLineAt (c.gainEnv, index);
            if (edges.in && local < edges.rIn)
                env *= (float) std::sin (halfPi * (double) local / (double) edges.rIn);
            else if (! edges.in && local < c.fadeIn)
                env *= (float) local / (float) c.fadeIn;
            if (edges.out && remaining < edges.rOut)
                env *= (float) std::sin (halfPi * (double) remaining / (double) edges.rOut);
            else if (! edges.out && remaining < c.fadeOut)
                env *= (float) remaining / (float) c.fadeOut;
            if (layered)
            {
                float cover = 1.0f;
                if (! scanAll)
                {
                    for (int i = 0; i < count; ++i)
                        cover *= coverAt (clips[upper[(size_t) i]], s, crossfadeSamples);
                }
                else
                {
                    for (size_t j = 0; j < clips.size(); ++j)
                        if (j != ci && clipPlays (clips[j]) && isUpperOf (clips[j], j, c, ci))
                            cover *= coverAt (clips[j], s, crossfadeSamples);
                }
                env *= cover;
            }
            const int destIdx = (int) (s - start);
            const int srcIdx = (int) index;
            for (int ch = 0; ch < channels; ++ch)
                dest.getWritePointer (ch)[destIdx] += src.getReadPointer (juce::jmin (ch, srcChannels - 1))[srcIdx] * env;
        }
    }

    // The clips of a track on [start, start + n), summed into `dest` (cleared first; n <= dest's length). Muted clips and clips without
    // audio are silent. A clip is gain, then the linear fades at its start and end, inside the clip only. Used by the real time path and
    // the render alike, so both hear the same thing.
    // Layered (F3): an upper clip (isUpperOf) covers the clips under it, so under it a lower clip is silent, and at its edges the two cross
    // over with an equal-power cos/sin pair. With `layered` off this is the plain sum. A clip that no upper clip overlaps in the block, no
    // edge of it lies over a lower clip, and that has no gain line takes the fast path below: the sum's own code.
    static void mixClipList (const std::vector<Clip>& clips, juce::int64 start, int n, juce::AudioBuffer<float>& dest,
                             bool layered, int crossfadeSamples)
    {
        dest.clear (0, n);
        const int channels = juce::jmin (2, dest.getNumChannels());
        if (channels <= 0 || n <= 0)
            return;
        for (size_t ci = 0; ci < clips.size(); ++ci)
        {
            const auto& c = clips[ci];
            if (c.mute || c.audio == nullptr || c.length <= 0)
                continue;
            const juce::int64 from = juce::jmax (start, c.start), to = juce::jmin (start + n, c.end());
            if (from >= to)
                continue;
            const auto& src = *c.audio;
            const int srcChannels = src.getNumChannels();
            const juce::int64 srcSamples = (juce::int64) src.getNumSamples();
            if (srcChannels <= 0 || srcSamples <= 0)
                continue;
            const juce::int64 sFrom = juce::jmax (from, c.start - c.offset);
            const juce::int64 sTo = juce::jmin (to, c.start - c.offset + srcSamples);
            if (sFrom >= sTo)
                continue;
            const float gain = juce::Decibels::decibelsToGain (c.gainDb, -100.0f);

            const Edges edges = layered ? edgesOf (clips, ci, crossfadeSamples) : Edges {};
            bool slow = ! c.gainEnv.empty() || (edges.in && from < c.start + edges.rIn) || (edges.out && to > c.end() - edges.rOut);
            for (size_t j = 0; layered && ! slow && j < clips.size(); ++j)
                slow = j != ci && clipPlays (clips[j]) && isUpperOf (clips[j], j, c, ci) && clips[j].end() > from && clips[j].start < to;
            if (slow)
            {
                mixClipPerSample (clips, ci, start, from, to, sFrom, sTo, gain, layered, crossfadeSamples, edges, dest, channels);
                continue;
            }

            const juce::int64 flatStart = c.fadeIn > 0 ? juce::jlimit (sFrom, sTo, c.start + c.fadeIn) : sFrom;
            const juce::int64 flatEnd = c.fadeOut > 0 ? juce::jlimit (flatStart, sTo, c.end() - c.fadeOut + 1) : sTo;

            auto addFadeSample = [&] (juce::int64 s)
            {
                const juce::int64 local = s - c.start;
                const int index = (int) (c.offset + local);
                float env = gain;
                if (local < c.fadeIn)
                    env *= (float) local / (float) c.fadeIn;
                const juce::int64 remaining = c.length - local;
                if (remaining < c.fadeOut)
                    env *= (float) remaining / (float) c.fadeOut;
                const int destIdx = (int) (s - start);
                for (int ch = 0; ch < channels; ++ch)
                    dest.getWritePointer (ch)[destIdx] += src.getReadPointer (juce::jmin (ch, srcChannels - 1))[index] * env;
            };

            for (juce::int64 s = sFrom; s < flatStart; ++s)
                addFadeSample (s);

            if (flatEnd > flatStart)
            {
                const int count = (int) (flatEnd - flatStart);
                const int destStart = (int) (flatStart - start);
                const int srcStart = (int) (c.offset + (flatStart - c.start));
                for (int ch = 0; ch < channels; ++ch)
                {
                    const int srcCh = juce::jmin (ch, srcChannels - 1);
                    juce::FloatVectorOperations::addWithMultiply (dest.getWritePointer (ch, destStart),
                                                                  src.getReadPointer (srcCh, srcStart),
                                                                  gain, count);
                }
            }

            for (juce::int64 s = flatEnd; s < sTo; ++s)
                addFadeSample (s);
        }
    }

    static void mixClips (const Track& t, juce::int64 start, int n, juce::AudioBuffer<float>& dest, bool layered, int crossfadeSamples)
    {
        mixClipList (t.clips, start, n, dest, layered, crossfadeSamples);
    }

    // The sustain pedal, the pitch bend and the channel pressure of each channel as the clips that play have left them before `at`: up and centred when none has set them.
    struct HeldControllers
    {
        std::array<int, 16> pedal {}, bend {}, pressure {};
    };
    // A clip's controllers are in order of time wherever they come from (Editor, the project's reader, a take, a MIDI file), so a block finds
    // its own without walking a take's hundred thousand. The first one at `sample` or later.
    static std::vector<MidiController>::const_iterator firstControllerFrom (const MidiClip& mc, const TempoMap& map, double clipStartBeats, double sample)
    {
        return std::partition_point (mc.controllers.begin(), mc.controllers.end(), [&] (const MidiController& c) { return map.beatsToSamples (clipStartBeats + c.beat) < sample; });
    }
    static HeldControllers heldControllers (const std::vector<MidiClip>& midiClips, const TempoMap& map, juce::int64 at)
    {
        HeldControllers held;
        std::array<double, 48> latest;   // when each was set: 16 pedals, 16 bends, 16 pressures
        latest.fill (-1.0);
        for (const auto& mc : midiClips)
        {
            if (mc.mute || mc.length <= 0 || mc.start >= at || mc.controllers.empty()) continue;
            const double clipStartBeats = map.samplesToBeats ((double) mc.start);
            // the list is in order of time, so the last one of each before `at` is what holds; only those are worked out in samples
            std::array<const MidiController*, 48> last {};
            const auto end = firstControllerFrom (mc, map, clipStartBeats, (double) juce::jmin (mc.end(), at));
            for (auto c = firstControllerFrom (mc, map, clipStartBeats, (double) mc.start); c < end; ++c)
            {
                const int slot = c->kind == MidiController::Kind::Cc && c->number == 64 ? 0 : c->kind == MidiController::Kind::Bend ? 16 : c->kind == MidiController::Kind::Pressure ? 32 : -1;
                if (slot >= 0 && c->channel >= 1 && c->channel <= 16) last[(size_t) (slot + c->channel - 1)] = &*c;
            }
            for (size_t i = 0; i < last.size(); ++i)
            {
                if (last[i] == nullptr) continue;
                const double when = map.beatsToSamples (clipStartBeats + last[i]->beat);
                if (when < latest[i]) continue;
                latest[i] = when;
                (i < 16 ? held.pedal : i < 32 ? held.bend : held.pressure)[i % 16] = last[i]->value;
            }
        }
        return held;
    }

    // Sends the pedal, the bend and the pressure of these channels (a bit each) as heldControllers has them: for a clip that set them and stopped playing, so its
    // own pedal-up never comes. A pedal, a wheel or a key that is held live keeps its value.
    static void restateControllers (const std::vector<MidiClip>& midiClips, const TempoMap& map, juce::int64 at, juce::uint16 channels, const LiveHeld& live, juce::MidiBuffer& dest)
    {
        if (channels == 0) return;
        const auto held = heldControllers (midiClips, map, at);
        for (int ch = 1; ch <= 16; ++ch)
        {
            if ((channels & (1u << (ch - 1))) == 0) continue;
            const auto i = (size_t) ch - 1;
            const int pedal = live.pedal[i] != 0 ? live.pedal[i] : held.pedal[i], bend = live.bend[i] != 0 ? live.bend[i] : held.bend[i];
            const int pressure = live.pressure[i] != 0 ? live.pressure[i] : held.pressure[i];
            dest.addEvent (juce::MidiMessage::controllerEvent (ch, 64, juce::jlimit (0, 127, pedal)), 0);
            dest.addEvent (juce::MidiMessage::pitchWheel (ch, juce::jlimit (0, 16383, bend + 8192)), 0);
            dest.addEvent (juce::MidiMessage::channelPressureChange (ch, juce::jlimit (0, 127, pressure)), 0);
        }
    }

    // Each note of the clip as it plays: fn (first sample, note-off sample, channel, pitch, velocity), cut to the clip.
    template <class Fn>
    static void forEachPlayedNote (const MidiClip& mc, const TempoMap& map, Fn&& fn)
    {
        const juce::int64 clipEnd = mc.end();
        const double clipStartBeats = map.samplesToBeats ((double) mc.start);
        for (const auto& note : mc.notes)
        {
            if (! std::isfinite (note.startBeat) || ! std::isfinite (note.durationBeats)
                || note.durationBeats <= 0.0 || note.velocity <= 0)
                continue;
            const double onS = map.beatsToSamples (clipStartBeats + note.startBeat);
            const double offS = map.beatsToSamples (clipStartBeats + note.startBeat + note.durationBeats);
            if (! std::isfinite (onS) || ! std::isfinite (offS) || onS >= (double) clipEnd || offS <= (double) mc.start)
                continue;
            const juce::int64 onSample = onS <= (double) mc.start ? mc.start : (juce::int64) std::llround (onS);
            const juce::int64 offSample = offS >= (double) clipEnd ? clipEnd : (juce::int64) std::llround (offS);
            if (onSample >= clipEnd || offSample <= onSample)
                continue;
            fn (onSample, offSample, juce::jlimit (1, 16, note.channel), juce::jlimit (0, 127, note.pitch), (juce::uint8) juce::jlimit (1, 127, note.velocity));
        }
    }

    static void collectMidiEvents (const std::vector<MidiClip>& midiClips, const TempoMap& map,
                                   juce::int64 start, int n, juce::MidiBuffer& dest,
                                   bool triggerSpanning = false, const BasicSynth* activeSynth = nullptr, const ActiveNoteMask* resume = nullptr)
    {
        if (n <= 0 || ! std::isfinite (map.sampleRate) || map.sampleRate <= 0.0)
            return;

        const juce::int64 blockEnd = start + n;
        auto forEachValidNote = [&] (auto&& fn)
        {
            for (const auto& mc : midiClips)
            {
                if (mc.mute || mc.length <= 0)
                    continue;
                if (mc.end() < start || mc.start >= blockEnd)
                    continue;
                forEachPlayedNote (mc, map, fn);
            }
        };

        // Controllers: each inside its clip and the block, after the note-offs of its sample and before the note-ons
        for (const auto& mc : midiClips)
        {
            if (mc.mute || mc.length <= 0 || mc.controllers.empty() || mc.end() < start || mc.start >= blockEnd)
                continue;
            const double clipStartBeats = map.samplesToBeats ((double) mc.start);
            for (auto it = firstControllerFrom (mc, map, clipStartBeats, (double) start - 1.0); it != mc.controllers.end(); ++it)
            {
                const auto& c = *it;
                if (! std::isfinite (c.beat)) continue;
                const double at = map.beatsToSamples (clipStartBeats + c.beat);
                if (at > (double) blockEnd) break;
                if (! std::isfinite (at) || at < (double) mc.start || at >= (double) mc.end()) continue;
                const juce::int64 sample = (juce::int64) std::llround (at);
                if (sample < start || sample >= blockEnd) continue;
                dest.addEvent (c.message(), (int) (sample - start));
            }
        }

        // Pass 1: emit all noteOff events in [start, start + n) before any noteOn at the same sample offset.
        forEachValidNote ([&] (juce::int64, juce::int64 offSample, int ch, int pitch, juce::uint8)
        {
            if (offSample >= start && offSample < start + n)
                dest.addEvent (juce::MidiMessage::noteOff (ch, pitch), (int) (offSample - start));
        });

        // Pass 2: emit all noteOn (and spanning) events in [start, start + n).
        forEachValidNote ([&] (juce::int64 onSample, juce::int64 offSample, int ch, int pitch, juce::uint8 vel)
        {
            if (onSample >= start && onSample < start + n)
                dest.addEvent (juce::MidiMessage::noteOn (ch, pitch, vel), (int) (onSample - start));
            else if ((triggerSpanning || (resume != nullptr && resume->isActive (ch, pitch))) && onSample < start && offSample > start
                     && (activeSynth == nullptr || ! activeSynth->isNoteActive (ch, pitch)))
                dest.addEvent (juce::MidiMessage::noteOn (ch, pitch, vel), 0);
        });
    }

    static void appendLiveMidiSlice (const juce::MidiBuffer& live, int offset, int count, juce::MidiBuffer& dest)
    {
        if (live.isEmpty() || count <= 0)
            return;
        for (const auto metadata : live)
        {
            if (metadata.samplePosition >= offset && metadata.samplePosition < offset + count)
                dest.addEvent (metadata.data, metadata.numBytes, metadata.samplePosition - offset);
        }
    }

    // Whether every buffer of these tracks can be resampled from `old` to `rate`: the reason in `error` when one would not fit the resampler.
    static bool canResampleTracks (const std::vector<std::unique_ptr<Track>>& list, double old, double rate, juce::String& error)
    {
        for (const auto& t : list)
        {
            for (auto* clipList : t->clipLists())
            for (auto& c : *clipList)
            {
                const auto& resampledBuffer = c.source != nullptr ? c.source : c.audio; // a stretched clip's source is what is resampled
                if (resampledBuffer == nullptr)
                    continue;
                const double wanted = std::ceil ((double) resampledBuffer->getNumSamples() / (old / rate)); // the length resampled() would want
                if (! std::isfinite (wanted) || wanted > (double) (std::numeric_limits<int>::max() - 16))
                {
                    error = "Clip '" + c.name + "' on track '" + t->name + "' cannot be resampled to " + juce::String (rate)
                            + " Hz; the rate is unchanged.";
                    return false;
                }
            }
            if (t->frozen && t->frozenAudio != nullptr)
            {
                const double wanted = std::ceil ((double) t->frozenAudio->getNumSamples() / (old / rate));
                if (! std::isfinite (wanted) || wanted > (double) (std::numeric_limits<int>::max() - 16))
                {
                    error = "Frozen audio on track '" + t->name + "' cannot be resampled to " + juce::String (rate)
                            + " Hz; the rate is unchanged.";
                    return false;
                }
            }
        }
        return true;
    }

    // Makes `rate` the session's rate (the device's, see the window). Message thread. Without clip audio it only sets the rate. With audio, every
    // buffer of the pool is resampled once (a buffer shared by clips stays shared), and every clip, marker and the loop is scaled to the new
    // rate in samples (so it keeps its seconds; a clip keeps at least one sample). Then every plugin of every track and the monitor chain
    // is set up again for the new rate. The undo steps are not converted: the window clears them. A rate that is the same changes nothing.
    // A rate whose resampled length would overflow int is refused whole, before anything changes.
    bool adoptRate (double rate, juce::String& error)
    {
        if (! (rate > 0.0) || ! std::isfinite (rate)) { error = "The sample rate must be above zero."; return false; }
        const juce::ScopedLock sl (lock);
        if (std::abs (rate - sampleRate) < 0.5)
            return true;
        const double old = sampleRate;
        const double k = old > 0.0 ? rate / old : 1.0;

        // pre-flight: every clip's buffer must fit the resampler's length guard before anything changes, so a refused rate leaves the
        // whole session as it was (a buffer kept at the old rate under a new one would be resampled down by the next adoptRate)
        if (old > 0.0 && ! canResampleTracks (tracks, old, rate, error))
            return false;

        // every distinct buffer of the clips, converted once; the old ones are kept alive until the clips are changed
        std::map<const juce::AudioBuffer<float>*, std::shared_ptr<const juce::AudioBuffer<float>>> converted;
        std::vector<std::shared_ptr<const juce::AudioBuffer<float>>> keepAlive;
        for (auto& t : tracks)
        {
            for (auto* clipList : t->clipLists())
            for (auto& c : *clipList)
            {
                if (c.source != nullptr && old > 0.0)
                {
                    // a stretched clip: the source is resampled (shared like the pool's buffers), its anchors scale with the rate, and the
                    // audio is rendered again from it; the position scaling below then applies to that audio as to any other
                    keepAlive.push_back (c.source);
                    auto found = converted.find (c.source.get());
                    if (found == converted.end())
                        found = converted.emplace (c.source.get(), std::make_shared<const juce::AudioBuffer<float>> (resampled (*c.source, old, rate))).first;
                    c.source = found->second;
                    for (auto& w : c.warp)
                    {
                        w.source = (juce::int64) std::llround ((double) w.source * k);
                        w.out = (juce::int64) std::llround ((double) w.out * k);
                    }
                    if (stretchProblem (c.source->getNumSamples(), rate, c.stretch, c.pitch, c.warp).isNotEmpty())
                    {
                        // the anchors collided at the new rate: the clip keeps its resampled file, unstretched
                        c.audio = c.source;
                        c.source = nullptr;
                        c.stretch = 1.0;
                        c.pitch = 0.0;
                        c.stretchFast = false;
                        c.warp.clear();
                    }
                    else
                    {
                        c.audio = stretchedAudioLocked (c, rate);
                    }
                    continue;
                }
                if (c.audio == nullptr && old > 0.0)
                    for (auto& w : c.warp) // a missing file's anchors move with the clip's positions, ready for when it is back
                    {
                        w.source = (juce::int64) std::llround ((double) w.source * k);
                        w.out = (juce::int64) std::llround ((double) w.out * k);
                    }
                if (c.audio == nullptr || old <= 0.0)
                    continue;
                keepAlive.push_back (c.audio);
                auto found = converted.find (c.audio.get());
                if (found == converted.end())
                    found = converted.emplace (c.audio.get(), std::make_shared<const juce::AudioBuffer<float>> (resampled (*c.audio, old, rate))).first;
                c.audio = found->second;
            }
            if (t->frozen && t->frozenAudio != nullptr && old > 0.0)
            {
                keepAlive.push_back (t->frozenAudio);
                auto found = converted.find (t->frozenAudio.get());
                if (found == converted.end())
                    found = converted.emplace (t->frozenAudio.get(), std::make_shared<const juce::AudioBuffer<float>> (resampled (*t->frozenAudio, old, rate))).first;
                t->frozenAudio = found->second;
            }
        }
        for (auto it = pool.begin(); it != pool.end();)
        {
            const auto alive = it->second.lock();
            const auto found = alive != nullptr ? converted.find (alive.get()) : converted.end();
            if (found != converted.end()) { it->second = found->second; ++it; }
            else it = pool.erase (it);
        }

        // bounded: a saved position at the limit times a large k (8 kHz to 48 kHz) would not fit in int64, so it lands on the limit
        const auto scale = [k] (juce::int64 v)
        {
            const double scaled = (double) v * k;
            if (! (scaled > 0.0)) return (juce::int64) 0;
            if (scaled >= (double) kMaxSafeSample) return kMaxSafeSample;
            return (juce::int64) std::llround (scaled);
        };
        for (auto& t : tracks)
        {
            for (auto* clipList : t->clipLists())
            for (auto& c : *clipList)
            {
                c.start = scale (c.start);
                c.offset = scale (c.offset);
                for (auto& p : c.gainEnv) p.at = scale (p.at); // the gain line is at source samples, so it moves with the audio
                c.length = juce::jmax ((juce::int64) 1, scale (c.length));
                if (c.audio != nullptr)
                {
                    const juce::int64 n = c.audio->getNumSamples();
                    c.offset = juce::jmin (c.offset, juce::jmax ((juce::int64) 0, n - 1));
                    c.length = juce::jmax ((juce::int64) 1, juce::jmin (c.length, n - c.offset));
                }
                c.fadeIn = juce::jmin (scale (c.fadeIn), c.length);
                c.fadeOut = juce::jmin (scale (c.fadeOut), c.length - c.fadeIn); // the two fades never overlap (Edit.h keeps the same rule)
            }
            if (old > 0.0)
                for (auto* midiList : t->midiClipLists())
                for (auto& mc : *midiList)
                {
                    mc.start = scale (mc.start);
                    mc.length = juce::jmax ((juce::int64) 1, scale (mc.length));
                }
            if (old > 0.0)
                for (auto& lane : t->automation)
                {
                    for (auto& pt : lane.points)
                        pt.sample = scale (pt.sample);
                    std::stable_sort (lane.points.begin(), lane.points.end(),
                                      [] (const AutoPoint& a, const AutoPoint& b) { return a.sample < b.sample; });
                }
        }
        for (auto& m : markers)
            m.start = scale (m.start);
        loopStart = scale (loopStart);
        loopEnd = scale (loopEnd);
        loopOn = loopOn && loopEnd > loopStart; // a narrow loop can scale to equal ends: off then, as load() and Editor::setLoop keep it
        punchStart = scale (punchStart);
        punchEnd = scale (punchEnd);

        setSampleRateLocked (rate);  // also the tempo's rate, and the monitor chain
        relockBeats (tempo, true);   // a beat-locked start is its beat at the new rate, not the scaled sample (the ticks do not change)
        prepareLocked (false);       // every plugin of every track
        publishPlaybackSnapshotLocked();
        if (old > 0.0) dirty = true;
        return true;
    }

    // ---- playing --------------------------------------------------------------------------------------------------------
    // Sets every plugin up for `sampleRate` and the block size, for real time or (nonRealtime) for rendering.
    void prepare (bool nonRealtime)
    {
        const juce::ScopedLock sl (lock);
        offline = nonRealtime;
        prepareLocked (nonRealtime);
    }

    // Clears the real-time latency compensation delay rings of every track (for example after a seek so stale audio is not heard).
    void clearDelayRings()
    {
        const juce::ScopedLock sl (lock);
        clearDelayRingsLocked();
    }

    // Audio thread: asks the next rolling block that gets the lock to clear the delay lines (and, with synths, to reset the synths) before it
    // renders. The audio thread does not wait for the lock itself; a block the lock misses leaves the request pending.
    void requestDelayClear (bool synths) noexcept
    {
        clearLinesRequest.store (true);
        if (synths)
            resetSynthsRequest.store (true);
    }

    // Audio thread: true while a requested clear has not happened yet (the block that asked for it missed the lock). The transport mutes
    // such a block and starts its fade in again, so the fade counts from the block that clears the lines.
    bool delayClearPending() const noexcept
    {
        return clearLinesRequest.load();
    }

    // One send of t, from `src` (its scratch before the fader, its post-fader output after it) into the send's bus, after the send's own
    // compensation line. A muted send still feeds its line, at gain 0, so unmuting it finds the right audio in the line. Audio thread.
    void sendBlock (Track& t, size_t si, const juce::AudioBuffer<float>& src, int count)
    {
        const auto& snd = t.sends[si];
        if (! juce::isPositiveAndBelow (snd.targetTrack, (int) tracks.size()) || ! tracks[(size_t) snd.targetTrack]->isBus())
            return;
        // the lines follow the sends under the lock (updateLatenciesLocked): a mismatch is not heard rather than read out of range
        if (si >= t.sendDelays.size())
            return;
        const float gain = snd.mute ? 0.0f : juce::Decibels::decibelsToGain (snd.levelDb, -100.0f);
        t.sendDelays[si].pushAndAdd (src, count, tracks[(size_t) snd.targetTrack]->busInput, 0, 2, gain);
    }

    // Empties every compensation line of t (a track that is skipped, or the lines' reset); the delays stay.
    static void clearDelayLines (Track& t)
    {
        t.mainDelay.clear();
        for (auto& line : t.sendDelays)
            line.clear();
        t.delayDirty = false;
    }

    // `out` is overwritten with [start, start + n) of the session (two channels, cut into kBlockSize pieces so every plugin and track
    // scratch stays within kBlockSize; n <= 0 does nothing). No loop here: the caller splits blocks at the loop's end. Audio thread.
    void processBlock (juce::AudioBuffer<float>& out, juce::int64 start)
    {
        const int n = out.getNumSamples();
        if (n <= 0)
            return;
        const juce::int64 began = juce::Time::getHighResolutionTicks();   // the block's whole time, for the engine stats (recordEngineBlock)
        out.clear();
        liveMidiScratch.clear();
        inputMidiScratch.clear();
        // both FIFOs play in both passes: a note played while the transport is stopped sounds now (the stopped pass runs the armed MIDI tracks
        // through their live input), rather than bursting at the next play
        const double nowMs = juce::Time::getMillisecondCounterHiRes();   // read once per block: every event is placed against the same time
        liveMidiFifo.drain (liveMidiScratch, n);
        inputMidiFifo.drain (inputMidiScratch, n, atomicSampleRate.load (std::memory_order_relaxed), nowMs);
        // the take keeps the hardware notes only (not the piano roll's preview). Taken before the try-lock, so the snapshot fallback records too.
        if (rollingPass.load (std::memory_order_relaxed) && midiRecorder.isRecording())
            captureMidiInput (inputMidiScratch, start);
        liveMidiScratch.addEvents (inputMidiScratch, 0, n, 0);
        const LiveHeld heldBefore = liveHeld;   // what is down where this block begins, the blocks that missed the lock included
        liveHeld.update (liveMidiScratch, 0, n);
        const juce::ScopedTryLock sl (lock);
        if (! sl.isLocked())
        {
            missedBlocks.fetch_add (1, std::memory_order_relaxed);
            // the snapshot plays the clips, so the stopped pass, which plays none, does not take it: its block stays silent
            if (rollingPass.load (std::memory_order_relaxed) && snapshotValid.load (std::memory_order_acquire))
                processBlockFromSnapshot (out, start);
            return;
        }
        // the stopped pass leaves the fallback and the discontinuity state alone: nothing plays, so nothing is discontinuous, and the synths
        // are not reset every block while the transport is stopped
        const bool rolling = rollingPass.load (std::memory_order_relaxed);
        if (rolling)
        {
            if (loudnessStopped)
                liveLoudness.requestReset();
            loudnessStopped = false;
        }
        else
            loudnessStopped = true;
        // a clear asked for by the transport (requestDelayClear) happens here, under the lock, before the block renders; the stopped pass leaves it pending
        const bool resetSynths = rolling && resetSynthsRequest.exchange (false);
        if (rolling && (clearLinesRequest.exchange (false) || resetSynths))
        {
            for (auto& t : tracks)
            {
                clearDelayLines (*t);
                if (resetSynths && t->synth != nullptr)
                    t->synth->reset();
            }
        }
        const bool wasFallback = rolling && lastBlockWasFallback;
        if (rolling)
            lastBlockWasFallback = false;
        const bool discontinuous = rolling && ! rendering() && lastProcessedEnd >= 0 && start != lastProcessedEnd;
        if (wasFallback || discontinuous)
        {
            for (auto& t : tracks)
            {
                if (t->synth != nullptr)
                    t->synth->reset();
                if (t->activeNotes.any())
                    t->pendingNoteFlush = true;
            }
        }
        if (! rendering())   // a release that a track did not get (it was disarmed, or the block missed the lock) is made good now
            for (auto& t : tracks)
                t->live.letGo (t->isMidi && t->armed ? heldBefore : LiveHeld {}, t->releasedNotes, t->releasedChannels);
        computeTrackAudibilityLocked (cachedAudibleScratch, cachedPreOnlyScratch);
        const int channels = juce::jmin (2, out.getNumChannels());
        bool hasMasterPlugin = false;
        for (const auto& s : masterChain)
            if (s->instance != nullptr && ! s->bypass) { hasMasterPlugin = true; break; }
        for (int done = 0; done < n; done += kBlockSize)
        {
            const int count = juce::jmin (kBlockSize, n - done);
            const juce::int64 blockStart = start + done;
            publishHead (blockStart, rolling);
            for (auto& t : tracks)
                if (t->isBus())
                    t->busInput.clear (0, count);

            BlockChunk chunk;
            chunk.blockStart = blockStart;
            chunk.done = done;
            chunk.count = count;
            chunk.channels = channels;
            chunk.resumeSpanning = wasFallback && done == 0;
            chunk.rolling = rolling;
            chunk.out = &out;
            runNodesOfChunk (chunk);
            EngineScope masterTime (engineStats.master.seconds);
            if (hasMasterPlugin && channels > 0 && masterScratch.getNumChannels() >= 2)
            {
                const int viewChannels = masterScratch.getNumChannels();
                for (int ch = 0; ch < viewChannels; ++ch)
                {
                    if (ch < channels) masterScratch.copyFrom (ch, 0, out, ch, done, count);
                    else masterScratch.clear (ch, 0, count);
                }
                juce::AudioBuffer<float> view (masterScratch.getArrayOfWritePointers(), viewChannels, count);
                midiScratch.clear();
                for (auto& s : masterChain)
                    processSlot (*s, view, midiScratch);
                for (int ch = 0; ch < channels; ++ch)
                    out.copyFrom (ch, done, masterScratch, ch, 0, count);
            }
        }
        // the stopped pass has no metronome: the click belongs to the transport (the count-in adds its own, in Source)
        if (rolling)
            addMetronome (out, start);
        out.applyGain (juce::Decibels::decibelsToGain (masterDb, -100.0f));
        if (channels > 0)
        {
            const float mL = out.getMagnitude (0, 0, n);
            if (std::isfinite (mL)) masterPeakL = juce::jmax (masterPeakL.load(), mL);
        }
        if (channels > 1)
        {
            const float mR = out.getMagnitude (1, 0, n);
            if (std::isfinite (mR)) masterPeakR = juce::jmax (masterPeakR.load(), mR);
        }
        // before the device clamp, as the peaks: the meter reads what the master sends, not what the device can take
        if (rolling && channels > 0)
            liveLoudness.push (out.getReadPointer (0), out.getReadPointer (channels > 1 ? 1 : 0), n);
        if (rolling)
            lastProcessedEnd = start + n;
        recordEngineBlock (began, n);
    }

    // One chunk (at most kBlockSize frames) of a locked processBlock: where it starts on the timeline and in the output.
    struct BlockChunk
    {
        juce::int64 blockStart;
        int done;
        int count;
        int channels;
        bool resumeSpanning;   // the first chunk after a block the lock missed (see runChain)
        bool rolling;          // the rolling pass (false: the stopped pass, see processMonitoringOnly)
        juce::AudioBuffer<float>* out;
    };

    // A counting semaphore that the audio thread posts and a worker waits on. No mutex or condition variable is involved on either side
    // (dispatch_semaphore on macOS, sem_t elsewhere; sem_init is not available on macOS).
    class WakeSignal
    {
    public:
        WakeSignal()
        {
#if defined(__APPLE__)
            sem = dispatch_semaphore_create (0);
#else
            sem_init (&sem, 0, 0);
#endif
        }
        ~WakeSignal()
        {
#if defined(__APPLE__)
            dispatch_release (sem);
#else
            sem_destroy (&sem);
#endif
        }
        WakeSignal (const WakeSignal&) = delete;
        WakeSignal& operator= (const WakeSignal&) = delete;

        void post() noexcept
        {
#if defined(__APPLE__)
            dispatch_semaphore_signal (sem);
#else
            sem_post (&sem);
#endif
        }
        void wait() noexcept
        {
#if defined(__APPLE__)
            dispatch_semaphore_wait (sem, DISPATCH_TIME_FOREVER);
#else
            while (sem_wait (&sem) != 0) {}   // EINTR: wait again
#endif
        }

    private:
#if defined(__APPLE__)
        dispatch_semaphore_t sem;
#else
        sem_t sem;
#endif
    };

    // The scheduler's workers (parallelTracks on): a fixed set of real-time threads made off the audio thread, each woken by its own WakeSignal
    // for one level. A worker runs renderNodeFirst on nodes that the level hands out by an atomic index, and the audio thread takes nodes too.
    // The level's barrier is two counts: the nodes finished and the woken workers that went back to sleep, so no worker is still in a level
    // when the next one starts. Joined in the destructor (the session rebuilds the pool when the device or the setting changes).
    class NodeWorkers
    {
    public:
        NodeWorkers (Session& s, int count, const juce::AudioWorkgroup* group, double rate) : session (s), workgroup (group)
        {
            const int fault = workerStartFault.load (std::memory_order_relaxed);
            for (int i = 0; i < count; ++i)
            {
                auto w = std::make_unique<Worker> (*this);
                // A worker that does not start is dropped: a level waits for the workers it woke, so only the started ones may be counted.
                // A real-time start that fails falls back to a normal thread at the highest priority.
                bool started = fault == 0 && w->startRealtimeThread (juce::Thread::RealtimeOptions{}.withApproximateAudioProcessingTime (kBlockSize, rate));
                if (! started && fault != 2)
                    started = w->startThread (juce::Thread::Priority::highest);
                if (started)
                    workers.push_back (std::move (w));
            }
            // A thread that has just been made may run much later on a busy machine, and a block that woke it would wait for that. Bounded: a pool that is
            // not ready by then works as it did, with that wait.
            for (int ms = 0; ms < 500 && readyWorkers.load (std::memory_order_acquire) < (int) workers.size(); ++ms)
                juce::Thread::sleep (1);
        }

        ~NodeWorkers()
        {
            stopping.store (true, std::memory_order_release);
            for (auto& w : workers)
                w->wake.post();
            for (auto& w : workers)
                w->stopThread (-1);   // joins: each worker leaves its loop and its workgroup
        }

        NodeWorkers (const NodeWorkers&) = delete;
        NodeWorkers& operator= (const NodeWorkers&) = delete;

        int workerCount() const noexcept { return (int) workers.size(); }

        // Audio thread: the first parts of `nodes` (one level's tracks that are not serial), with up to workerCount() workers. The caller
        // takes nodes too, so a level of n nodes wakes at most n - 1 workers; the caller waits for every node and every woken worker.
        void runLevel (const std::vector<int>& nodes, const BlockChunk& c) noexcept
        {
            const int total = (int) nodes.size();
            const int woken = juce::jmax (0, juce::jmin ((int) workers.size(), total - 1));
            levelNodes = nodes.data();
            levelTotal = total;
            levelChunk = &c;
            nextIndex.store (0, std::memory_order_relaxed);
            doneNodes.store (0, std::memory_order_relaxed);
            acked.store (0, std::memory_order_relaxed);
            for (int i = 0; i < woken; ++i)   // the post publishes the fields above to the worker
                workers[(size_t) i]->wake.post();
            drain();
            while (doneNodes.load (std::memory_order_acquire) < total || acked.load (std::memory_order_acquire) < woken)
                std::this_thread::yield();
        }

    private:
        struct Worker : public juce::Thread
        {
            explicit Worker (NodeWorkers& o) : juce::Thread ("Olympus track worker"), owner (o) {}
            void run() override { owner.serve (wake); }
            NodeWorkers& owner;
            WakeSignal wake;
        };

        // Worker thread: joins the device's workgroup once (when it has one), then runs one level per wake-up.
        void serve (WakeSignal& wake) noexcept
        {
            juce::ScopedNoDenormals noDenormals;   // the same float results as the audio thread (its own denormal state)
            juce::WorkgroupToken token;
            if (workgroup != nullptr && *workgroup)
                workgroup->join (token);
            readyWorkers.fetch_add (1, std::memory_order_release);
            for (;;)
            {
                wake.wait();
                if (stopping.load (std::memory_order_acquire))
                    return;
                drain();
                acked.fetch_add (1, std::memory_order_release);
            }
        }

        // Any thread: takes nodes of the current level until none is left, and renders the first part of each.
        void drain() noexcept
        {
            for (;;)
            {
                const int idx = nextIndex.fetch_add (1, std::memory_order_relaxed);
                if (idx >= levelTotal)
                    return;
                // the node's flag is the second part's go-ahead (runNodesOfChunk), so it is stored where the caller reads it after the barrier
                session.nodeActive[(size_t) levelNodes[idx]] = session.renderNodeFirst (levelNodes[idx], *levelChunk);
                doneNodes.fetch_add (1, std::memory_order_release);
            }
        }

        Session& session;
        const juce::AudioWorkgroup* workgroup;
        std::vector<std::unique_ptr<Worker>> workers;
        std::atomic<bool> stopping { false };
        std::atomic<int> readyWorkers { 0 };
        const int* levelNodes = nullptr;
        int levelTotal = 0;
        const BlockChunk* levelChunk = nullptr;
        std::atomic<int> nextIndex { 0 }, doneNodes { 0 }, acked { 0 };
    };

    // Audio thread: runs the scheduler over one chunk. Serial (the topological loop, as before the scheduler) unless parallelTracks is on and
    // the graph has levels. With it on, a level's first parts run on the workers, then its second parts and the serial-only nodes run here
    // in the topological order. Within a level the first parts are independent; the second parts (every write into a shared destination)
    // run in the topological order, so the sums match the serial loop.
    void runNodesOfChunk (const BlockChunk& c)
    {
        juce::ScopedNoDenormals noDenormals;   // the caller and the workers round the same way: denormals flushed in both paths
        if (! cachedParallelOk || ! parallelTracksOn.load (std::memory_order_relaxed))
        {
            for (int ti : cachedTopoOrder)
                if (renderNodeFirst (ti, c))
                    renderNodeSecond (ti, c);
            return;
        }
        for (size_t L = 0; L < cachedLevels.size(); ++L)
        {
            const auto& parallel = cachedLevelParallel[L];
            if (nodeWorkers != nullptr && parallel.size() >= 2)
                nodeWorkers->runLevel (parallel, c);
            else
                for (int ti : parallel)
                    nodeActive[(size_t) ti] = renderNodeFirst (ti, c);
            for (int ti : cachedLevels[L])
            {
                // a node whose plugins share state runs here, on the audio thread, in the serial order
                if (cachedSerialOnly[(size_t) ti])
                    nodeActive[(size_t) ti] = renderNodeFirst (ti, c);
                if (nodeActive[(size_t) ti])
                    renderNodeSecond (ti, c);
            }
        }
    }

    // Part one of a node: its clips or input, its MIDI and chain, the polarity and the fader and pan into its postScratch. It writes only the
    // node's own buffers, its peaks and its clocks. Returns false when the node is silent for this chunk (then there is no part two).
    bool renderNodeFirst (int ti, const BlockChunk& c)
    {
        auto& t = *tracks[(size_t) ti];
        EngineScope nodeTime (t.engine.seconds);   // this node's share of the block: its chain, instrument and fader (part two adds its sends)
        const bool isAudible = (size_t) ti < cachedAudibleScratch.size() && cachedAudibleScratch[(size_t) ti];
        const bool preOnly = (size_t) ti < cachedPreOnlyScratch.size() && cachedPreOnlyScratch[(size_t) ti];
        const bool rolling = c.rolling;
        // a track plays its clips, or its input while it monitors (monitoringInput); the stopped pass plays nothing else
        const bool monitors = monitoringInput (t, rolling);
        // an armed MIDI track is a source in the stopped pass too: its live input plays (its clips do not, see runChain)
        const bool hasSource = t.isBus() || monitors || (t.isMidi && t.armed)
                               || (rolling && ((t.frozen && t.frozenAudio != nullptr) || ! t.clips.empty() || ! t.midiClips.empty() || t.isMidi));
        if (! (isAudible || preOnly) || ! hasSource)
        {
            if (t.synth != nullptr)
                t.synth->reset();
            if (t.activeNotes.any() || t.releasedChannels != 0)
            {
                if (t.scratch.getNumChannels() >= 2)
                {
                    t.midi.clear();
                    t.activeNotes.appendNoteOffs (t.midi, 0);
                    restateControllers (t.midiClips, tempo, c.blockStart, t.releasedChannels, {}, t.midi);
                    t.scratch.clear (0, c.count);
                    juce::AudioBuffer<float> instView (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), c.count);
                    if (t.instrument != nullptr && t.instrument->instance != nullptr && ! t.instrument->bypass)
                        processSlot (*t.instrument, instView, t.midi);
                    for (auto& s : t.chain)
                        if (s->instance != nullptr && ! s->bypass && s->instance->acceptsMidi())
                            processSlot (*s, instView, t.midi);
                }
                t.activeNotes.reset();
            }
            t.pendingNoteFlush = false;
            t.releasedNotes.reset();
            t.releasedChannels = 0;
            t.live = {};
            // skipped: its delays must not come back with stale audio when it plays again
            if (t.delayDirty)
                clearDelayLines (t);
            t.scratch.clear (0, c.count);
            t.postScratch.clear (0, c.count);
            return false;
        }
        const juce::MidiBuffer* live = (! t.isBus() && t.isMidi && t.armed) ? &liveMidiScratch : nullptr;
        // the first block after a block the lock missed: the notes that sound across it start again, so a held bass or pad does not
        // stay silent until its next note (the missed block played none of them, see processBlockFromSnapshot)
        runChain (t, c.blockStart, c.count, live, c.done, c.resumeSpanning);
        t.delayDirty = true;

        t.postScratch.clear (0, c.count);
        float pL = 0.0f, pR = 0.0f;
        // the fader's signal is the track's output, which is its own latency late (the compensation comes after the fader), less what the
        // post-fader slots still add to it
        const juce::int64 autoOffset = (((size_t) ti < cachedOutLat.size()) ? (juce::int64) cachedOutLat[(size_t) ti] : (juce::int64) cachedMaxLatency)
                                       - (juce::int64) t.postLatency();
        mixTrackBlock (t.scratch, t.postScratch, 0, c.count, c.blockStart - autoOffset, t.gainDb, t.pan,
                       findActiveLane (t.automation, "volume"), findActiveLane (t.automation, "pan"),
                       vcaDbOfLocked (ti), t.width, &pL, &pR);
        if (t.hasPostFader())
        {
            runPostFader (t, c.count);
            // the meter shows what leaves the track
            pL = t.postScratch.getMagnitude (0, 0, c.count);
            pR = t.postScratch.getMagnitude (1, 0, c.count);
        }
        if (preOnly)
        {
            // muted: the output, the meter and a sidechain that reads this track hear silence (the post slots still ran, so their state goes on)
            t.postScratch.clear (0, c.count);
            return true;
        }
        if (std::isfinite (pL)) t.peakL = juce::jmax (t.peakL.load(), pL);
        if (std::isfinite (pR)) t.peakR = juce::jmax (t.peakR.load(), pR);
        return true;
    }

    // Part two of a node, in the serial loop's order: its pre-fader sends (from its scratch), its post-fader sends, then its main output's line.
    // Every write into a shared destination (a bus, the device's output) is here, and the levels make the destinations' adds come in topological order.
    void renderNodeSecond (int ti, const BlockChunk& c)
    {
        auto& t = *tracks[(size_t) ti];
        EngineScope nodeTime (t.engine.seconds);
        for (size_t si = 0; si < t.sends.size(); ++si)
            if (t.sends[si].preFader)
                sendBlock (t, si, t.scratch, c.count);
        if ((size_t) ti < cachedPreOnlyScratch.size() && cachedPreOnlyScratch[(size_t) ti])
        {
            // as for a skipped track: what the post-fader routes held is not heard, now or when the mute is lifted
            t.mainDelay.clear();
            for (size_t si = 0; si < t.sends.size() && si < t.sendDelays.size(); ++si)
                if (! t.sends[si].preFader)
                    t.sendDelays[si].clear();
            return;
        }
        for (size_t si = 0; si < t.sends.size(); ++si)
            if (! t.sends[si].preFader)
                sendBlock (t, si, t.postScratch, c.count);

        if (juce::isPositiveAndBelow (t.outputTrack, (int) tracks.size()) && tracks[(size_t) t.outputTrack]->isBus())
            t.mainDelay.pushAndAdd (t.postScratch, c.count, tracks[(size_t) t.outputTrack]->busInput, 0, 2, 1.0f);
        else
            t.mainDelay.pushAndAdd (t.postScratch, c.count, *c.out, c.done, c.channels, 1.0f);
    }

    // Audio thread, under `lock`, at the end of a locked block: the block's load and each node's share of it, then the nodes' clocks are
    // cleared for the next block. Without a sample rate there is no block time to divide by, so nothing is counted.
    void recordEngineBlock (juce::int64 began, int n) noexcept
    {
        const double seconds = juce::Time::highResolutionTicksToSeconds (juce::Time::getHighResolutionTicks() - began);
        const double duration = sampleRate > 0.0 ? (double) n / sampleRate : 0.0;
        if (duration > 0.0)
        {
            const double load = seconds / duration;
            engineStats.whole.addLoad (load);
            if (load > 1.0) ++engineStats.overBudget;
            engineStats.master.addLoad (engineStats.master.seconds / duration);
            for (auto& t : tracks)
                t->engine.addLoad (t->engine.seconds / duration);
        }
        engineStats.master.seconds = 0.0;
        for (auto& t : tracks)
            t->engine.seconds = 0.0;
    }

    // The stopped transport (F6): what the monitoring tracks hear, through their chains, the buses, the master chain and the fader, as
    // processBlock makes it, with no clips, no MIDI, no metronome and no move of the playhead (`start` is the held position). The caller runs
    // processMonitor after it, as for playback. Audio thread.
    void processMonitoringOnly (juce::AudioBuffer<float>& out, juce::int64 start)
    {
        rollingPass.store (false, std::memory_order_relaxed);
        processBlock (out, start);
        rollingPass.store (true, std::memory_order_relaxed);
    }

    // Audio thread, the transport stopped with nothing to play them (no monitoring track, no armed MIDI track): the notes of the block are taken out
    // of both FIFOs and dropped, so that a track armed later does not sound them all at once.
    void dropLiveMidi (int n) noexcept
    {
        liveMidiScratch.clear();
        inputMidiScratch.clear();
        liveMidiFifo.drain (liveMidiScratch, juce::jmax (1, n));
        inputMidiFifo.drain (inputMidiScratch, juce::jmax (1, n), atomicSampleRate.load (std::memory_order_relaxed), juce::Time::getMillisecondCounterHiRes());
        liveHeld.update (liveMidiScratch, 0, juce::jmax (1, n));
        liveHeld.update (inputMidiScratch, 0, juce::jmax (1, n));
    }

    // Audio thread. The hardware notes of a block that the take keeps: note on and off, control changes (all but the channel mode
    // messages, 120 and up), pitch bend, both pressures and program changes, each at `start` plus its offset in the block.
    // Allocates nothing, takes no lock.
    void captureMidiInput (const juce::MidiBuffer& input, juce::int64 start) noexcept
    {
        for (const auto metadata : input)
        {
            if (metadata.numBytes < 2)
                continue;
            const auto* d = metadata.data;
            const int kind = d[0] & 0xF0, size = (kind == 0xC0 || kind == 0xD0) ? 2 : 3;
            if (kind >= 0x80 && kind < 0xF0 && metadata.numBytes >= size && ! (kind == 0xB0 && d[1] >= 120))
                midiRecorder.push (start + metadata.samplePosition, d, size);
        }
    }

    // ---- rendering ------------------------------------------------------------------------------------------------------
    // Who else can bring audio files back into the project: each editor's undo and redo steps, and the named snapshots of the server and of the
    // window. `collect` adds their paths and `where` says what they are; the owner puts itself here while it lives.
    struct FileKeeper
    {
        const void* owner = nullptr;
        juce::String where;
        std::function<void (std::set<juce::String>&)> collect;
    };
    std::vector<FileKeeper> historyFiles;
    void addFileKeeper (FileKeeper keeper)
    {
        const juce::ScopedLock sl (lock);
        historyFiles.push_back (std::move (keeper));
    }
    void removeFileKeeper (const void* owner)
    {
        const juce::ScopedLock sl (lock);
        historyFiles.erase (std::remove_if (historyFiles.begin(), historyFiles.end(), [owner] (const FileKeeper& k) { return k.owner == owner; }), historyFiles.end());
    }

    // False, with the reason, when one of `targets` is a file the session uses: the audio of a clip (in any playlist), the original a clip's
    // effects were rendered from, or a frozen track's audio. Writing there would replace the recording with the render. The files of the edits
    // in the undo history, of the clipboard and of the named snapshots count too: an undo, a paste or a restore would bring the clip back over the render.
    bool canWriteOver (const std::vector<juce::File>& targets, juce::String& error) const
    {
        // the same file under another path (a link to the folder) counts too
        const auto same = [] (const juce::File& a, const juce::File& b)
        {
            return a == b || (a.existsAsFile() && b.existsAsFile() && a.getFileIdentifier() != 0 && a.getFileIdentifier() == b.getFileIdentifier()
                              && a.getSize() == b.getSize() && a.getLastModificationTime() == b.getLastModificationTime());
        };
        const auto check = [&] (const juce::File& used, const juce::String& where)
        {
            if (used == juce::File()) return true;
            for (const auto& target : targets)
                if (same (used, target))
                {
                    error = target.getFullPathName() + " is audio this project uses (" + where + "), and it would be replaced. Choose another folder. Nothing was written.";
                    return false;
                }
            return true;
        };
        const juce::ScopedLock sl (lock);
        for (const auto& t : tracks)
        {
            if (! check (t->frozenFile, "the frozen audio of track '" + t->name + "'")) return false;
            for (const auto* clips : std::as_const (*t).clipLists())
                for (const auto& c : *clips)
                    if (! check (c.file, "on track '" + t->name + "'") || ! check (c.fxOriginal, "the original of a clip with effects on track '" + t->name + "'"))
                        return false;
        }
        for (const auto& keeper : historyFiles)
        {
            std::set<juce::String> paths;   // the steps repeat the same few files
            keeper.collect (paths);
            for (const auto& path : paths)
                if (juce::File::isAbsolutePath (path) && ! check (juce::File (path), keeper.where)) return false;
        }
        return true;
    }

    // The name of a track's stem, without its extension, and the names of the stems a render would write now (the audible tracks). Under the lock.
    juce::String stemNameLocked (int track) const
    {
        return juce::String (track + 1).paddedLeft ('0', 2) + "-" + juce::File::createLegalFileName (tracks[(size_t) track]->name);
    }
    juce::StringArray stemNamesLocked() const
    {
        std::vector<bool> audible, preOnly;
        computeTrackAudibilityLocked (audible, preOnly);
        juce::StringArray names;
        for (int ti = 0; ti < (int) tracks.size(); ++ti)
            if (audible[(size_t) ti]) names.add (stemNameLocked (ti));
        return names;
    }

    // Writes every audible track as a WAV of its own (named `NN-track.wav`, after its clips, chain, fader and pan, aligned to the audio:
    // the chain's latency is taken off the front; no master gain), and the mix (the stems summed, with the master gain). All tracks run
    // together, block by block, which is what a plugin that listens to the others (Hestia's bus) needs. `progress` gets 0..1 and returns
    // false to stop. Covers [0, length() + tail). The files are written under temporary names and take their own when the whole run
    // succeeded, so a stop or an error leaves an earlier render as it was; a file the session uses is refused before anything is written.
    bool renderStems (const RenderOptions& options, RenderResult& result, juce::String& error, const std::function<bool (float)>& progress = {})
    {
        juce::ScopedNoDenormals noDenormals;   // the offline loop runs every block of the render in this scope
        struct Busy { std::atomic<bool>& flag; explicit Busy (std::atomic<bool>& f) : flag (f) { flag = true; } ~Busy() { flag = false; } };
        const Busy busy (renderBusy);   // set before the lock is taken: the message thread sees it while this waits for the lock too
        const juce::ScopedLock sl (lock);
        if (tracks.empty()) { error = "There are no tracks."; return false; }
        if (sampleRate <= 0.0) { error = "Nothing to render: no audio has been added."; return false; }
        if (! options.writeStems && ! options.writeMix) { error = "Nothing to write: stems and mix are both off."; return false; }
        // The tail is at most a minute: a reverb or delay ringing out, not a way to write hours of silence.
        const double tail = std::isfinite (options.tailSeconds) ? juce::jlimit (0.0, limits::kTailSeconds, options.tailSeconds) : 0.0;
        const juce::int64 stemLength = length() + (juce::int64) std::llround (tail * sampleRate);
        if (stemLength > (juce::int64) (limits::kRenderHours * 3600.0 * sampleRate)) { error = "The render would be longer than three hours."; return false; }
        const auto mixFile = options.folder.getChildFile ("mix.wav");
        const auto stemFile = [&] (int ti) { return options.folder.getChildFile (stemNameLocked (ti) + ".wav"); };
        std::vector<bool> trackAudible, trackPreOnly;
        computeTrackAudibilityLocked (trackAudible, trackPreOnly);
        {
            std::vector<juce::File> targets;
            if (options.writeMix) targets.push_back (mixFile);
            if (options.writeStems)
                for (int ti = 0; ti < (int) tracks.size(); ++ti)
                    if (trackAudible[(size_t) ti]) targets.push_back (stemFile (ti));
            if (! canWriteOver (targets, error)) return false;
            for (const auto& f : targets)
                if (f.isDirectory()) { error = "Cannot write " + f.getFullPathName() + ": a folder has that name."; return false; }
        }
        if (! options.folder.createDirectory().wasOk()) { error = "Cannot make the folder " + options.folder.getFullPathName(); return false; }
        const OfflineScope offlineScope (*this); // plugins in render mode for this function; back to real time on every way out

        struct Out { int trackIndex = -1; Track* track = nullptr; std::unique_ptr<juce::AudioFormatWriter> writer; juce::File file; int latency = 0; float left = 1.0f, right = 1.0f; juce::int64 written = 0; float peak = 0.0f; };
        std::vector<Out> outs;
        std::unique_ptr<juce::AudioFormatWriter> mixWriter;
        std::vector<PendingFile> pending;   // what this run writes, under temporary names until it is complete
        const auto openPending = [&] (const juce::File& target)
        {
            const auto temp = target.getSiblingFile ("." + target.getFileNameWithoutExtension() + ".part.wav");
            pending.push_back ({ temp, target });
            auto writer = makeWriter (temp, options.bits, error);
            if (writer == nullptr) error = error.replace (temp.getFileName(), target.getFileName());   // the name the user knows
            return writer;
        };
        // a stop, or an error after files were made: this run's files go, and those of an earlier render stay as they were
        const auto discardRun = [&]
        {
            for (auto& o : outs) o.writer.reset();
            mixWriter.reset();
            for (auto& p : pending) p.temp.deleteFile();
        };
        std::vector<int> topoOrder, inLat, outLat;
        computeRoutingLocked (topoOrder, inLat, outLat);
        std::vector<int> trackToOut (tracks.size(), -1);
        for (int ti = 0; ti < (int) tracks.size(); ++ti)
        {
            if (! trackAudible[(size_t) ti]) continue;
            auto& t = tracks[(size_t) ti];
            Out o;
            o.trackIndex = ti;
            o.track = t.get();
            o.latency = outLat[(size_t) ti];
            trackGains (*o.track, vcaDbOfLocked (ti), o.left, o.right);
            o.file = stemFile (ti);
            if (options.writeStems)
            {
                o.writer = openPending (o.file);
                if (o.writer == nullptr) { discardRun(); return false; }
            }
            trackToOut[(size_t) ti] = (int) outs.size();
            outs.push_back (std::move (o));
        }
        if (outs.empty()) { error = "No track is audible (all muted, or others soloed and none solo-isolated)."; return false; }

        if (options.writeMix)
        {
            mixWriter = openPending (mixFile);
            if (mixWriter == nullptr)
            {
                if (error.isEmpty()) error = "Writing mix.wav failed.";
                discardRun();
                return false;
            }
        }

        // one route of a track into a bus, delayed like the real-time route (DelayLine.h): the same lines, not a copy of their code
        struct EdgeDelay
        {
            int dstBus = -1;
            bool preFader = false;
            float gain = 1.0f;
            DelayLine line;
        };
        std::vector<std::vector<EdgeDelay>> edgeDelays (tracks.size());
        for (int ti = 0; ti < (int) tracks.size(); ++ti)
        {
            const bool preOnly = trackPreOnly[(size_t) ti];
            if (! trackAudible[(size_t) ti] && ! preOnly) continue;
            const auto& t = *tracks[(size_t) ti];
            auto addEdge = [&] (int targetBus, bool preFader, float gain)
            {
                if (! juce::isPositiveAndBelow (targetBus, (int) tracks.size()) || ! tracks[(size_t) targetBus]->isBus())
                    return;
                EdgeDelay ed;
                ed.dstBus = targetBus;
                ed.preFader = preFader;
                ed.gain = gain;
                ed.line.setDelay (inLat[(size_t) targetBus] - outLat[(size_t) ti] + (preFader ? t.postLatency() : 0));   // as updateLatenciesLocked
                edgeDelays[(size_t) ti].push_back (std::move (ed));
            };
            for (const auto& snd : t.sends)
                if (! snd.mute && (snd.preFader || ! preOnly))
                    addEdge (snd.targetTrack, snd.preFader, juce::Decibels::decibelsToGain (snd.levelDb, -100.0f));
            if (t.outputTrack >= 0 && ! preOnly)
                addEdge (t.outputTrack, false, 1.0f);
        }

        int totalLatency = 0;
        for (auto& o : outs) totalLatency = juce::jmax (totalLatency, o.latency);
        const int masterLat = options.writeMix ? masterLatencyLocked() : 0;
        int masterChannels = 2;
        bool hasMasterPlugin = false;
        if (options.writeMix)
        {
            for (const auto& s : masterChain)
            {
                if (s->instance != nullptr && ! s->bypass)
                {
                    hasMasterPlugin = true;
                    masterChannels = juce::jmax (masterChannels, s->instance->getTotalNumInputChannels(), s->instance->getTotalNumOutputChannels());
                }
            }
        }
        const int mixRingSize = totalLatency + kBlockSize;
        juce::AudioBuffer<float> mixRing (2, options.writeMix ? mixRingSize : 0);
        mixRing.clear();
        juce::AudioBuffer<float> masterBlock (masterChannels, (options.writeMix && hasMasterPlugin) ? kBlockSize : 0);
        const float masterGain = juce::Decibels::decibelsToGain (masterDb, -100.0f);
        float mixPeak = 0.0f;
        juce::int64 mixFlushed = 0;

        const juce::int64 mixTotalInput = stemLength + masterLat;
        const juce::int64 end = stemLength + totalLatency + masterLat;
        juce::AudioBuffer<float> block (2, kBlockSize);
        struct HeadStop
        {
            Session& session;
            juce::int64 pos = 0;
            ~HeadStop() { session.publishHead (pos, false); }
        } headStop { *this, 0 };

        for (juce::int64 start = 0; start < end; start += kBlockSize)
        {
            const int n = (int) juce::jmin ((juce::int64) kBlockSize, end - start);
            headStop.pos = start;
            publishHead (start, true);
            for (auto& t : tracks)
                if (t->isBus())
                    t->busInput.clear (0, n);

            for (int ti : topoOrder)
            {
                auto& t = *tracks[(size_t) ti];
                if (! trackAudible[(size_t) ti] && ! trackPreOnly[(size_t) ti])
                {
                    t.scratch.clear (0, n);
                    t.postScratch.clear (0, n);
                    continue;
                }
                runChain (t, start, n);
                for (int ch = 0; ch < 2; ++ch)
                {
                    auto* sDst = t.scratch.getWritePointer (ch);
                    for (int i = 0; i < n; ++i)
                        if (! std::isfinite (sDst[i]))
                            sDst[i] = 0.0f;
                }
                const auto* volLane = findActiveLane (t.automation, "volume");
                const auto* panLane = findActiveLane (t.automation, "pan");
                const int trackLat = outLat[(size_t) ti] - t.postLatency();   // the fader's signal: before the post-fader slots
                const float vcaDb = vcaDbOfLocked (ti);
                const bool widened = t.width != 1.0f;
                if (volLane == nullptr && panLane == nullptr && ! widened)
                {
                    float gL = 1.0f, gR = 1.0f;
                    trackGains (t, vcaDbOfLocked (ti), gL, gR);
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        t.postScratch.copyFrom (ch, 0, t.scratch, ch, 0, n);
                        t.postScratch.applyGain (ch, 0, n, ch == 0 ? gL : gR);
                    }
                }
                else
                {
                    float same = 1.0f, cross = 0.0f;
                    widthGains (t.width, same, cross);
                    const float* src0 = t.scratch.getReadPointer (0);
                    const float* src1 = t.scratch.getReadPointer (1);
                    float* dst0 = t.postScratch.getWritePointer (0);
                    float* dst1 = t.postScratch.getWritePointer (1);
                    for (int i = 0; i < n; ++i)
                    {
                        const juce::int64 stemPos = start + i - trackLat;
                        const float gainDb = volLane != nullptr ? autoNormToDb (volLane->evaluateAt (stemPos)) : t.gainDb;
                        const float panVal = panLane != nullptr ? juce::jlimit (-1.0f, 1.0f, panLane->evaluateAt (stemPos) * 2.0f - 1.0f) : t.pan;
                        const float g = faderGain (gainDb, vcaDb);
                        float pL = 1.0f, pR = 1.0f;
                        panGains (panVal, pL, pR);
                        float a = src0[i], b = src1[i];
                        if (widened)
                        {
                            const float l = same * a + cross * b;
                            const float r = cross * a + same * b;
                            a = l;
                            b = r;
                        }
                        dst0[i] = a * (g * pL);
                        dst1[i] = b * (g * pR);
                    }
                }
                if (t.hasPostFader())
                    runPostFader (t, n);
                for (int ch = 0; ch < 2; ++ch)
                {
                    auto* dst = t.postScratch.getWritePointer (ch);
                    for (int i = 0; i < n; ++i)
                        if (! std::isfinite (dst[i]))
                            dst[i] = 0.0f;
                }
                if (trackPreOnly[(size_t) ti])
                    t.postScratch.clear (0, n);   // as renderNodeFirst: only the pre-fader sends hear a muted track
                for (auto& ed : edgeDelays[(size_t) ti])
                    ed.line.pushAndAdd (ed.preFader ? t.scratch : t.postScratch, n, tracks[(size_t) ed.dstBus]->busInput, 0, 2, ed.gain);

                const int outIdx = trackToOut[(size_t) ti];
                if (outIdx < 0) continue;
                auto& o = outs[(size_t) outIdx];
                // this block holds output samples [start, start + n): sample j of it is stem sample j - latency
                const juce::int64 first = juce::jmax ((juce::int64) 0, (juce::int64) o.latency - start);
                const juce::int64 last = juce::jmin ((juce::int64) n, stemLength + o.latency - start);
                if (last <= first) continue;
                const int count = (int) (last - first);
                block.setSize (2, count, false, false, true);
                for (int ch = 0; ch < 2; ++ch)
                {
                    block.copyFrom (ch, 0, t.postScratch, ch, (int) first, count);
                    const float mag = block.getMagnitude (ch, 0, count);
                    if (std::isfinite (mag))
                        o.peak = juce::jmax (o.peak, mag);
                }
                if (options.writeStems && o.writer != nullptr && ! o.writer->writeFromAudioSampleBuffer (block, 0, count))
                {
                    error = "Writing " + o.file.getFileName() + " failed.";
                    discardRun();
                    return false;
                }
                if (options.writeMix && t.outputTrack < 0)
                {
                    const juce::int64 dest = start + first - o.latency;
                    const int r0 = (int) (dest % mixRingSize);
                    const int s1 = juce::jmin (count, mixRingSize - r0);
                    const int s2 = count - s1;
                    for (int ch = 0; ch < 2; ++ch)
                    {
                        mixRing.addFrom (ch, r0, block, ch, 0, s1, 1.0f);
                        if (s2 > 0)
                            mixRing.addFrom (ch, 0, block, ch, s1, s2, 1.0f);
                    }
                }
            }
            if (options.writeMix)
            {
                const juce::int64 readyEnd = juce::jmin (mixTotalInput, start + n - totalLatency);
                while (mixFlushed < readyEnd)
                {
                    const int r0 = (int) (mixFlushed % mixRingSize);
                    const int chunk = (int) juce::jmin (readyEnd - mixFlushed, (juce::int64) (mixRingSize - r0), (juce::int64) kBlockSize);
                    const juce::int64 outStart = mixFlushed;
                    const juce::int64 outEnd = mixFlushed + chunk;
                    const juce::int64 keepFrom = juce::jmax (outStart, (juce::int64) masterLat);
                    const juce::int64 keepTo = juce::jmin (outEnd, (juce::int64) masterLat + stemLength);
                    const int keepCount = keepTo > keepFrom ? (int) (keepTo - keepFrom) : 0;
                    const int keepOffset = keepCount > 0 ? (int) (keepFrom - outStart) : 0;

                    if (hasMasterPlugin)
                    {
                        for (int ch = 0; ch < masterChannels; ++ch)
                        {
                            if (ch < 2) masterBlock.copyFrom (ch, 0, mixRing, ch, r0, chunk);
                            else masterBlock.clear (ch, 0, chunk);
                        }
                        mixRing.clear (r0, chunk);
                        juce::AudioBuffer<float> masterView (masterBlock.getArrayOfWritePointers(), masterChannels, chunk);
                        midiScratch.clear();
                        for (auto& s : masterChain)
                            processSlot (*s, masterView, midiScratch);
                        if (keepCount > 0)
                        {
                            for (int ch = 0; ch < 2; ++ch)
                            {
                                masterBlock.applyGain (ch, keepOffset, keepCount, masterGain);
                                auto* dst = masterBlock.getWritePointer (ch, keepOffset);
                                for (int i = 0; i < keepCount; ++i)
                                    if (! std::isfinite (dst[i]))
                                        dst[i] = 0.0f;
                                const float mag = masterBlock.getMagnitude (ch, keepOffset, keepCount);
                                if (std::isfinite (mag))
                                    mixPeak = juce::jmax (mixPeak, mag);
                            }
                            juce::AudioBuffer<float> stereoOut (masterBlock.getArrayOfWritePointers(), 2, keepOffset + keepCount);
                            if (! mixWriter->writeFromAudioSampleBuffer (stereoOut, keepOffset, keepCount))
                            {
                                error = "Writing mix.wav failed.";
                                discardRun();
                                return false;
                            }
                        }
                    }
                    else
                    {
                        if (keepCount > 0)
                        {
                            for (int ch = 0; ch < 2; ++ch)
                            {
                                mixRing.applyGain (ch, r0 + keepOffset, keepCount, masterGain);
                                auto* dst = mixRing.getWritePointer (ch, r0 + keepOffset);
                                for (int i = 0; i < keepCount; ++i)
                                    if (! std::isfinite (dst[i]))
                                        dst[i] = 0.0f;
                                const float mag = mixRing.getMagnitude (ch, r0 + keepOffset, keepCount);
                                if (std::isfinite (mag))
                                    mixPeak = juce::jmax (mixPeak, mag);
                            }
                            if (! mixWriter->writeFromAudioSampleBuffer (mixRing, r0 + keepOffset, keepCount))
                            {
                                error = "Writing mix.wav failed.";
                                discardRun();
                                return false;
                            }
                        }
                        mixRing.clear (r0, chunk);
                    }
                    mixFlushed += chunk;
                }
            }
            if (progress && ! progress ((float) ((double) (start + n) / (double) end)))
            {
                discardRun();   // the caller says nothing
                result.stopped = true;
                error = "Stopped.";
                return false;
            }
        }
        for (auto& o : outs) o.writer.reset();   // closed, so the files are complete before they are moved
        mixWriter.reset();
        if (! moveIntoPlace (pending, error)) return false;
        for (auto& o : outs)
        {
            if (options.writeStems)
                result.stems.push_back ({ o.track->name, o.file.getFullPathName(), o.peak > 0.0f ? (double) juce::Decibels::gainToDecibels (o.peak) : -200.0 });
        }
        if (options.writeMix)
        {
            result.mixFile = mixFile.getFullPathName();
            result.mixPeakDb = (double) juce::Decibels::gainToDecibels (mixPeak, -200.0f);
        }
        result.seconds = (double) stemLength / sampleRate;
        return true;
    }

    // ---- the project file -----------------------------------------------------------------------------------------------
    // Every slot's state is read from its plugin at this moment. A clip keeps its file even when the audio is missing.
    // The clips and MIDI clips of a track or of one playlist, as <Clip> and <MidiClip> children of `e`. One writer for both, so a playlist
    // reads back as the track's own clips do (readClipsXml).
    static void writeClipsXml (juce::XmlElement* e, const std::vector<Clip>& clips, const std::vector<MidiClip>& midiClips, const juce::File& relativeTo, bool forUndo)
    {
        for (auto& c : clips)
        {
            auto* k = e->createNewChildElement ("Clip");
            k->setAttribute ("name", c.name);
            k->setAttribute ("file", c.file != juce::File() && relativeTo != juce::File()
                                          ? c.file.getRelativePathFrom (relativeTo.getParentDirectory())
                                          : c.file.getFullPathName());
            k->setAttribute ("path", c.file.getFullPathName());
            k->setAttribute ("start", juce::String (c.start));
            k->setAttribute ("offset", juce::String (c.offset));
            k->setAttribute ("length", juce::String (c.length));
            k->setAttribute ("gainDb", (double) c.gainDb);
            k->setAttribute ("fadeIn", juce::String (c.fadeIn));
            k->setAttribute ("fadeOut", juce::String (c.fadeOut));
            k->setAttribute ("mute", c.mute);
            k->setAttribute ("layer", c.layer);
            if (c.beatLocked) k->setAttribute ("beatTicks", juce::String (c.beatTicks));
            if (c.takeGroup >= 0)
            {
                k->setAttribute ("takeGroup", c.takeGroup);
                k->setAttribute ("takeIndex", c.takeIndex);
                k->setAttribute ("comp", c.comp);
            }
            for (const auto& p : c.gainEnv)
            {
                auto* pe = k->createNewChildElement ("GainPoint");
                pe->setAttribute ("at", juce::String (p.at));
                pe->setAttribute ("db", (double) p.db);
            }
            if (c.isStretched()) // written only when stretched, so an unstretched project keeps its bytes
            {
                k->setAttribute ("stretch", juce::String (c.stretch, 17)); // 17 decimals: the ratio reads back to the same bits
                k->setAttribute ("pitch", juce::String (c.pitch, 17));
                k->setAttribute ("stretchFast", c.stretchFast);
                for (const auto& w : c.warp)
                {
                    auto* we = k->createNewChildElement ("Warp");
                    we->setAttribute ("source", juce::String (w.source));
                    we->setAttribute ("out", juce::String (w.out));
                }
            }
            if (! c.fx.empty()) // written only with effects, so an unused clip keeps its bytes; the original is written as the clip's file is
            {
                k->setAttribute ("originalFile", c.fxOriginal != juce::File() && relativeTo != juce::File()
                                                     ? c.fxOriginal.getRelativePathFrom (relativeTo.getParentDirectory())
                                                     : c.fxOriginal.getFullPathName());
                k->setAttribute ("originalPath", c.fxOriginal.getFullPathName());
                for (const auto& fx : c.fx)
                {
                    auto* fe = k->createNewChildElement ("Effect");
                    fe->setAttribute ("plugin", fx.plugin);
                    fe->setAttribute ("state", fx.state.toBase64Encoding());
                }
            }
        }
        for (auto& mc : midiClips)
        {
            auto* k = e->createNewChildElement ("MidiClip");
            k->setAttribute ("name", mc.name);
            if (forUndo) k->setAttribute ("identity", juce::String (mc.identity.value));
            k->setAttribute ("start", juce::String (mc.start));
            k->setAttribute ("length", juce::String (mc.length));
            k->setAttribute ("mute", mc.mute);
            if (mc.beatLocked) k->setAttribute ("beatTicks", juce::String (mc.beatTicks));
            for (auto& note : mc.notes)
            {
                auto* ne = k->createNewChildElement ("Note");
                ne->setAttribute ("startBeat", note.startBeat);
                ne->setAttribute ("durationBeats", note.durationBeats);
                ne->setAttribute ("pitch", note.pitch);
                ne->setAttribute ("velocity", note.velocity);
                ne->setAttribute ("channel", note.channel);
            }
            for (auto& c : mc.controllers)
            {
                auto* ce = k->createNewChildElement ("Controller");
                ce->setAttribute ("beat", c.beat);
                ce->setAttribute ("kind", MidiController::kindName (c.kind));
                if (c.kind == MidiController::Kind::Cc || c.kind == MidiController::Kind::KeyPressure) ce->setAttribute ("number", c.number);
                ce->setAttribute ("value", c.value);
                ce->setAttribute ("channel", c.channel);
            }
        }
    }

    std::unique_ptr<juce::XmlElement> toXml (const juce::File& relativeTo, bool forUndo = false) const
    {
        auto xml = std::make_unique<juce::XmlElement> ("OlympusProject");
        xml->setAttribute ("version", anyControllers (true) ? kProjectVersion : anyAbsentStrip() ? kProjectVersionAbsentStrip : anyControllers() ? kProjectVersionControllers : anyWidth() ? kProjectVersionWidth : anyMuteKeepsPreSends() ? kProjectVersionMute : anyPostFader() ? kProjectVersionPost : anySoloFlags() ? kProjectVersionSolo : ! scenes.empty() ? kProjectVersionScenes : anyEffects() ? kProjectVersionEffects
                                      : anyPlaylists() ? kProjectVersionPlaylists : anyStretched() ? kProjectVersionStretched
                                      : (tempo.needsVersion5() || anyBeatLocked()) ? kProjectVersionBeats : kProjectVersionPlain);
        xml->setAttribute ("name", name);
        xml->setAttribute ("sampleRate", sampleRate);
        xml->setAttribute ("masterDb", (double) masterDb);
        xml->setAttribute ("loopStart", juce::String (loopStart));
        xml->setAttribute ("loopEnd", juce::String (loopEnd));
        xml->setAttribute ("loopOn", loopOn);
        xml->setAttribute ("punchOn", punchOn);
        xml->setAttribute ("punchStart", juce::String (punchStart));
        xml->setAttribute ("punchEnd", juce::String (punchEnd));
        xml->setAttribute ("metronome", metronomeOn);
        xml->setAttribute ("snap", snapOn);
        xml->setAttribute ("grid", (int) grid);
        xml->setAttribute ("layered", layered);
        xml->setAttribute ("crossfadeMs", crossfadeMs);
        xml->setAttribute ("tsNum", tempo.meters.front().numerator);
        xml->setAttribute ("tsDen", tempo.meters.front().denominator);
        for (std::size_t i = 0; i < tempo.points.size(); ++i)
        {
            auto* e = xml->createNewChildElement ("Tempo");
            e->setAttribute ("beat", tempo.points[i].beat);
            e->setAttribute ("bpm", tempo.points[i].bpm);
            if (tempo.rampsFrom (i))
                e->setAttribute ("ramp", 1);
        }
        for (std::size_t i = 1; i < tempo.meters.size(); ++i)
        {
            auto* e = xml->createNewChildElement ("Meter");
            e->setAttribute ("bar", tempo.meters[i].bar);
            e->setAttribute ("num", tempo.meters[i].numerator);
            e->setAttribute ("den", tempo.meters[i].denominator);
        }
        for (auto& m : markers)
        {
            auto* e = xml->createNewChildElement ("Marker");
            e->setAttribute ("name", m.name);
            e->setAttribute ("sample", juce::String (m.start));
            if (m.beatLocked) e->setAttribute ("beatTicks", juce::String (m.beatTicks));
        }
        auto* groupsXml = xml->createNewChildElement ("Groups");
        for (const auto& g : groups)
        {
            auto* ge = groupsXml->createNewChildElement ("Group");
            ge->setAttribute ("name", g.name);
            if (g.colour != 0)
                ge->setAttribute ("colour", juce::String::toHexString ((juce::int64) g.colour).toUpperCase());
            ge->setAttribute ("active", g.active);
            ge->setAttribute ("gain", g.gain);
            ge->setAttribute ("mute", g.mute);
            ge->setAttribute ("solo", g.solo);
            ge->setAttribute ("arm", g.arm);
            ge->setAttribute ("vcaDb", (double) g.vcaDb);
        }
        for (auto& t : tracks)
        {
            auto* e = xml->createNewChildElement ("Track");
            e->setAttribute ("name", t->name);
            if (t->colour != 0)
                e->setAttribute ("colour", juce::String::toHexString ((juce::int64) t->colour).toUpperCase());
            e->setAttribute ("polarity", t->polarity);
            e->setAttribute ("monitor", monitorName (t->monitor));
            e->setAttribute ("group", t->group);
            e->setAttribute ("kind", t->isBus() ? "bus" : (t->kind == TrackKind::Midi ? "midi" : "audio"));
            e->setAttribute ("outputTrack", t->outputTrack);
            if (t->mixOrder != Track::kNoMixOrder)
                e->setAttribute ("mixOrder", t->mixOrder);
            e->setAttribute ("pan", (double) t->pan);
            if (t->width != 1.0f)
                e->setAttribute ("width", (double) t->width);
            e->setAttribute ("gainDb", (double) t->gainDb);
            e->setAttribute ("mute", t->mute);
            e->setAttribute ("solo", t->solo);
            if (t->soloIsolate)
                e->setAttribute ("soloIsolate", true);
            if (t->soloSafe)
                e->setAttribute ("soloSafe", true);
            if (! t->mutePreSends)
                e->setAttribute ("mutePreSends", false);
            e->setAttribute ("armed", t->armed);
            e->setAttribute ("inputLeft", t->inputLeft);
            e->setAttribute ("inputRight", t->inputRight);
            e->setAttribute ("isMidi", t->isMidi);
            e->setAttribute ("showAutomation", t->showAutomation);
            e->setAttribute ("showTakes", t->showTakes);
            e->setAttribute ("activeAutoTarget", t->activeAutoTarget);
            e->setAttribute ("frozen", t->frozen);
            if (t->frozen && t->frozenFile != juce::File())
            {
                e->setAttribute ("frozenFile", relativeTo != juce::File()
                                                   ? t->frozenFile.getRelativePathFrom (relativeTo.getParentDirectory())
                                                   : t->frozenFile.getFullPathName());
                e->setAttribute ("frozenPath", t->frozenFile.getFullPathName());
            }
            for (const auto& snd : t->sends)
            {
                auto* se = e->createNewChildElement ("Send");
                se->setAttribute ("targetTrack", snd.targetTrack);
                se->setAttribute ("levelDb", (double) snd.levelDb);
                se->setAttribute ("preFader", snd.preFader);
                se->setAttribute ("mute", snd.mute);
            }
            writeClipsXml (e, t->clips, t->midiClips, relativeTo, forUndo);
            // The other playlists: a <Playlist> with its clips, the playing one with none (its clips are the Clip children above).
            if (! t->playlists.empty())
                for (std::size_t pi = 0; pi < t->playlists.size(); ++pi)
                {
                    const auto& p = t->playlists[pi];
                    auto* pe = e->createNewChildElement ("Playlist");
                    pe->setAttribute ("name", p.name);
                    pe->setAttribute ("active", juce::String ((int) pi == t->activePlaylist ? "true" : "false"));
                    writeClipsXml (pe, p.clips, p.midiClips, relativeTo, forUndo);
                }
            if (t->instrument != nullptr)
                writeSlotXml (*e, "Instrument", *t->instrument);
            for (auto& s : t->chain)
                writeSlotXml (*e, "Slot", *s);
            for (const auto& lane : t->automation)
            {
                auto* ae = e->createNewChildElement ("AutomationLane");
                ae->setAttribute ("targetId", lane.targetId);
                ae->setAttribute ("slotIndex", lane.slotIndex);
                ae->setAttribute ("paramIndex", lane.paramIndex);
                ae->setAttribute ("enabled", lane.enabled);
                ae->setAttribute ("mode", autoModeName (lane.mode));
                for (const auto& pt : lane.points)
                {
                    auto* pe = ae->createNewChildElement ("Point");
                    pe->setAttribute ("sample", juce::String (pt.sample));
                    pe->setAttribute ("value", (double) pt.value);
                    pe->setAttribute ("curve", (int) pt.curve);
                }
            }
        }
        auto* mc = xml->createNewChildElement ("MasterChain");
        for (auto& s : masterChain)
            writeSlotXml (*mc, "Plugin", *s);
        writeScenesXml (*xml);
        return xml;
    }

    bool save (const juce::File& file, juce::String& error)
    {
        const auto nextName = file.getFileNameWithoutExtension(); // the project is named after its file
        std::unique_ptr<juce::XmlElement> xml;
        const StatePrefetch states (*this); // the plugins' states are read before the lock is taken
        {
            const juce::ScopedLock sl (lock);
            const auto previousName = name;
            name = nextName;
            xml = toXml (file);
            name = previousName;
        }
        file.getParentDirectory().createDirectory();
        juce::TemporaryFile temp (file);
        if (! xml->writeTo (temp.getFile()) || ! temp.overwriteTargetFileWithTemporary())
        {
            error = "Cannot write " + file.getFullPathName();
            return false;
        }
        const juce::ScopedLock sl (lock);
        name = nextName;
        projectFile = file;
        dirty = false;
        bumpRevision();
        return true;
    }

    // Writes the project to `file` and leaves the session as it is: the name, the project file and the dirty flag do not change (the
    // autosave, Olympus' MainComponent). Holds the lock while the XML is made, like save(); the file is written beside and moved over.
    bool saveCopy (const juce::File& file, juce::String& error)
    {
        std::unique_ptr<juce::XmlElement> xml;
        const StatePrefetch states (*this);
        {
            const juce::ScopedLock sl (lock);
            xml = toXml (file);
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

    // Reads a project. A clip whose audio is gone stays (silent, with its length) and a plugin that is not installed stays (passed
    // through), both with their settings, so saving again loses nothing; each is a line in `warnings`. A version 1 track (one file, no
    // clips) becomes one clip at sample 0 covering the whole file.
    bool load (const juce::File& file, juce::String& error)
    {
        const auto xml = juce::parseXML (file);
        if (xml == nullptr || ! xml->hasTagName ("OlympusProject")) { error = file.getFileName() + " is not an Olympus project."; return false; }
        if (xml->getIntAttribute ("version", 1) > kProjectVersion) { error = "This project is from a newer Olympus."; return false; }

        pool.clear(); // the rate of the project may differ from the one the pool was read at
        const auto savedRateText = xml->getStringAttribute ("sampleRate");
        const double savedRate = xml->getDoubleAttribute ("sampleRate", 0.0);
        // a saved 0 is the rate the app itself does not know yet and stays unknown in silence, and so does no attribute at all; anything
        // else that is not a rate in the band (a NaN, a negative, one no device runs at, or text that is not a number and reads as 0.0)
        // becomes unknown too, and is said with the text as it was saved. An unknown rate is set by the device or by a file.
        const bool rateIsUsable = std::isfinite (savedRate) && savedRate >= kMinValidRate && savedRate <= kMaxValidRate;
        const double initialRate = rateIsUsable ? savedRate : 0.0;
        juce::String initialProblem;
        if (! (initialRate > 0.0) && savedRateText.isNotEmpty() && savedRateText != "0")
            initialProblem = "The saved sample rate '" + savedRateText + "' is not a rate Olympus can use, so it is unknown until the device sets one.";

        loadSlotsDone = 0;
        loadSlotsTotal = countSavedPlugins (*xml);
        auto parsed = parseXml (*xml, file.getParentDirectory(), initialRate, initialProblem);

        const juce::ScopedLock sl (lock);
        clearProjectPlayheadsLocked();
        tracks = std::move (parsed.tracks);
        refreshMonitoringLocked();
        groups = std::move (parsed.groups);
        masterChain = std::move (parsed.masterChain);
        setSampleRateLocked (parsed.rate);
        attachProjectPlayheadsLocked();
        tempo = parsed.tempo;
        if (sampleRate > 0.0) tempo.sampleRate = sampleRate;
        markers = std::move (parsed.markers);
        masterDb = parsed.masterDb;
        scenes = std::move (parsed.scenes);
        loopStart = parsed.loopStart;
        loopEnd = parsed.loopEnd;
        loopOn = parsed.loopOn;
        punchOn = parsed.punchOn;
        punchStart = parsed.punchStart;
        punchEnd = parsed.punchEnd;
        metronomeOn = parsed.metronomeOn;
        snapOn = parsed.snapOn;
        grid = parsed.grid;
        layered = parsed.layered;
        crossfadeMs = parsed.crossfadeMs;
        updateCrossfadeLocked();
        projectFile = file;
        name = xml->getStringAttribute ("name", file.getFileNameWithoutExtension());
        warnings = parsed.problems;
        const double finalRate = sampleRate > 0.0 ? sampleRate : 48000.0;
        const bool needsPrepare = std::any_of (parsed.slotPreparedRates.begin(), parsed.slotPreparedRates.end(),
                                               [finalRate] (double r) { return std::abs (r - finalRate) > 0.5; });
        if (needsPrepare)
            prepareLocked (false);
        else
        {
            for (auto& t : tracks)
                makeTrackLocked (*t);
            monitorScratch.setSize (kMaxMonitorChannels, kBlockSize, false, true, false);
            updateLatenciesLocked();
            clearDelayRingsLocked();
        }
        publishPlaybackSnapshotLocked();
        dirty = false;
        resetEngineStats();   // the counts describe the project just opened (an undo restores structure, not the counts)
        missedBlocks.store (0);
        bumpRevision();
        return true;
    }

    // Restores tracks, master chain and timeline state from an XML snapshot (structural undo/redo) without touching projectFile, monitor or undo.
    // An XML written at another sample rate is read at its own rate and then converted by adoptRate, as a project opened under a device at
    // another rate is: its positions count that rate's samples. False (the reason in `why`) changes nothing.
    bool restoreEditXml (const juce::XmlElement& xml, juce::StringArray* warningsOut = nullptr, juce::String* why = nullptr)
    {
        if (! xml.hasTagName ("OlympusProject"))
            return false;
        if (xml.getIntAttribute ("version", 1) > kProjectVersion)
            return false;

        juce::File baseDir;
        double currentRate = 0.0;
        {
            const juce::ScopedLock sl (lock);
            baseDir = projectFile != juce::File() ? projectFile.getParentDirectory() : juce::File();
            currentRate = sampleRate;
        }
        // an undo step names the folder its relative paths were written against (Editor::captureStructuralXml), which a Save As may have left
        if (const auto undoBase = xml.getStringAttribute ("undoBase"); undoBase.isNotEmpty() && juce::File::isAbsolutePath (undoBase) && juce::File (undoBase).isDirectory())
            baseDir = juce::File (undoBase);
        const double xmlRate = xml.getDoubleAttribute ("sampleRate", 0.0);
        const double usableXmlRate = (std::isfinite (xmlRate) && xmlRate >= kMinValidRate && xmlRate <= kMaxValidRate) ? xmlRate : 0.0;
        const bool convert = currentRate > 0.0 && usableXmlRate > 0.0 && std::abs (usableXmlRate - currentRate) >= 0.5;
        const double parseRate = convert || currentRate <= 0.0 ? usableXmlRate : currentRate;

        if (convert)
            pool.clear();   // it holds the files at the session's rate, and this XML is read at another
        auto parsed = parseXml (xml, baseDir, parseRate);
        if (juce::String problem; convert && ! canResampleTracks (parsed.tracks, usableXmlRate, currentRate, problem))
        {
            pool.clear();
            if (why != nullptr) *why = problem;
            return false;
        }

        const juce::ScopedLock sl (lock);
        clearProjectPlayheadsLocked();
        tracks = std::move (parsed.tracks);
        ++trackOrder;
        refreshMonitoringLocked();
        groups = std::move (parsed.groups);
        masterChain = std::move (parsed.masterChain);
        attachProjectPlayheadsLocked();
        masterDb = parsed.masterDb;
        scenes = std::move (parsed.scenes);
        tempo = parsed.tempo;
        if (sampleRate > 0.0)
            tempo.sampleRate = sampleRate;
        markers = std::move (parsed.markers);
        loopStart = parsed.loopStart;
        loopEnd = parsed.loopEnd;
        loopOn = parsed.loopOn;
        punchOn = parsed.punchOn;
        punchStart = parsed.punchStart;
        punchEnd = parsed.punchEnd;
        metronomeOn = parsed.metronomeOn;
        grid = parsed.grid;
        snapOn = parsed.snapOn;
        layered = parsed.layered;
        crossfadeMs = parsed.crossfadeMs;
        updateCrossfadeLocked();
        if (warningsOut != nullptr)
            *warningsOut = parsed.problems;
        if (convert)
        {
            // everything put in above counts samples of the XML's rate: the session is at that rate for the length of this conversion
            sampleRate = usableXmlRate;
            tempo.sampleRate = usableXmlRate;
            juce::String problem;
            const bool converted = adoptRate (currentRate, problem);
            jassertquiet (converted);   // canResampleTracks answered for it
            pool.clear();   // converted twice (the file to the XML's rate, that to the session's): an undo, or a clip added later, reads the file itself
        }

        prepareLocked (offline);
        updateLatenciesLocked();
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
        return true;
    }

    // The settings of one plugin as it is now.
    // Message thread. Reads every plugin's state BEFORE the caller takes `lock`, so a sampler's multi-megabyte state is not copied while the audio
    // callback's try-lock fails (a dropped block). Only the message thread changes a chain, so the slots cannot move meanwhile. stateOf then
    // answers from this map; the guard clears it, so a later edit never sees an old state.
    struct StatePrefetch
    {
        explicit StatePrefetch (const Session& owner) : session (owner)
        {
            if (! juce::MessageManager::getInstance()->isThisTheMessageThread())
                return; // another thread reads under the lock, as before
            const auto take = [this] (const Slot& slot)
            {
                if (slot.instance != nullptr)
                    slot.instance->getStateInformation (session.prefetched[&slot]);
            };
            for (const auto& t : session.tracks)
            {
                if (t->instrument != nullptr) take (*t->instrument);
                for (const auto& sl : t->chain) take (*sl);
            }
            for (const auto& sl : session.masterChain) take (*sl);
            for (const auto& sl : session.monitor) take (*sl);
        }
        ~StatePrefetch() { session.prefetched.clear(); }
        StatePrefetch (const StatePrefetch&) = delete;
        StatePrefetch& operator= (const StatePrefetch&) = delete;
        const Session& session;
    };
    mutable std::unordered_map<const Slot*, juce::MemoryBlock> prefetched;

    juce::MemoryBlock stateOf (const Slot& s) const
    {
        if (const auto it = prefetched.find (&s); it != prefetched.end())
            return it->second;
        juce::MemoryBlock mb;
        if (s.instance != nullptr) s.instance->getStateInformation (mb);
        else mb = s.savedState;
        return mb;
    }

    // Everything an edit can change (tracks' clips and mix, master, timeline), copied out for undo.
    EditState captureEdit() const
    {
        const juce::ScopedLock sl (lock);
        EditState e;
        for (auto& t : tracks)
        {
            e.clips.push_back (t->clips);
            e.midiClips.push_back (t->midiClips);
            e.playlists.push_back (t->playlists);
            e.activePlaylist.push_back (t->activePlaylist);
            e.automation.push_back (t->automation);
            EditState::Mix mix;
            mix.name = t->name;
            mix.gainDb = t->gainDb;
            mix.pan = t->pan;
            mix.width = t->width;
            mix.mute = t->mute;
            mix.solo = t->solo;
            mix.soloIsolate = t->soloIsolate;
            mix.soloSafe = t->soloSafe;
            mix.mutePreSends = t->mutePreSends;
            mix.monitor = t->monitor;
            e.mix.push_back (mix);
        }
        for (const auto& g : groups)
            e.groupVcaDb.push_back (g.vcaDb);
        e.masterDb = masterDb;
        e.scenes = scenes;
        e.tempo = tempo;
        e.markers = markers;
        e.loopStart = loopStart;
        e.loopEnd = loopEnd;
        e.loopOn = loopOn;
        e.punchOn = punchOn;
        e.punchStart = punchStart;
        e.punchEnd = punchEnd;
        e.metronomeOn = metronomeOn;
        return e;
    }

    // What the clips of a track hold down where the last block ended: the notes that have started and whose note-off is still to come, and the pedal and bend.
    struct Sounding
    {
        std::vector<int> notes; // (channel - 1) * 128 + pitch, sorted; a pitch two clips hold is there twice
        HeldControllers controllers;
    };
    mutable int midiClipsScanned = 0;   // how many clips it has read, for the tests: it runs twice in every step of a drag
    static constexpr int kAllTracks = -1;
    std::vector<Sounding> soundingLocked (int only = kAllTracks) const   // of every track, or of one: the others are empty then
    {
        std::vector<Sounding> all;
        const juce::int64 now = lastProcessedEnd;
        if (now < 0) return all;   // nothing has played
        all.resize (tracks.size());
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            if (only != kAllTracks && only != (int) i) continue;
            midiClipsScanned += (int) tracks[i]->midiClips.size();
            for (const auto& mc : tracks[i]->midiClips)
                if (! mc.mute && mc.length > 0 && mc.start < now && mc.end() >= now)
                    forEachPlayedNote (mc, tempo, [&] (juce::int64 on, juce::int64 off, int ch, int pitch, juce::uint8)
                    {
                        if (on < now && off >= now) all[i].notes.push_back ((ch - 1) * 128 + pitch);
                    });
            std::sort (all[i].notes.begin(), all[i].notes.end());
            all[i].controllers = heldControllers (tracks[i]->midiClips, tempo, now);
        }
        return all;
    }

    // After an edit of the clips, with what sounded before it: a note no clip holds any more (its clip was cut, moved or muted, the note deleted or
    // transposed) will never get its note-off, so it ends in the next block, and a pedal or bend whose clip went goes back to what the clips say now
    // (runChain). Nothing else on the track is touched, but a note that another clip holds at the same pitch starts again. A note that is held again before that
    // block (a clip dragged off and back) goes on. `only`: what `before` was taken with. Under the lock.
    void releaseStoppedLocked (const std::vector<Sounding>& before, int only = kAllTracks)
    {
        if (before.size() != tracks.size() || before.empty()) return;
        const auto after = soundingLocked (only);
        if (after.size() != before.size()) return;
        for (size_t i = 0; i < before.size(); ++i)
        {
            auto& t = *tracks[i];
            std::vector<int> stopped;
            std::set_difference (before[i].notes.begin(), before[i].notes.end(), after[i].notes.begin(), after[i].notes.end(), std::back_inserter (stopped));
            for (const int n : stopped)
                t.releasedNotes.set (n / 128 + 1, n % 128);
            std::vector<int> held;
            std::set_difference (after[i].notes.begin(), after[i].notes.end(), before[i].notes.begin(), before[i].notes.end(), std::back_inserter (held));
            for (const int n : held)
                t.releasedNotes.clear (n / 128 + 1, n % 128);
            const auto& was = before[i].controllers;
            const auto& is = after[i].controllers;
            for (size_t ch = 0; ch < 16; ++ch)
                if ((was.pedal[ch] != 0 && was.pedal[ch] != is.pedal[ch]) || (was.bend[ch] != 0 && was.bend[ch] != is.bend[ch])
                    || (was.pressure[ch] != 0 && was.pressure[ch] != is.pressure[ch]))
                    t.releasedChannels = (juce::uint16) (t.releasedChannels | (1u << ch));
        }
    }

    // Puts an edit back. Ignored when the number of tracks is not the one the edit was taken with (tracks are not undone).
    void restoreEdit (const EditState& e)
    {
        const juce::ScopedLock sl (lock);
        if (e.clips.size() != tracks.size() || e.midiClips.size() != tracks.size() || e.mix.size() != tracks.size()
            || e.playlists.size() != tracks.size() || e.activePlaylist.size() != tracks.size())
            return;
        const auto sounding = soundingLocked();
        for (size_t i = 0; i < tracks.size(); ++i)
        {
            auto& t = *tracks[i];
            t.clips = e.clips[i];
            t.midiClips = e.midiClips[i];
            t.playlists = e.playlists[i];
            t.activePlaylist = e.activePlaylist[i];
            if (e.automation.size() == tracks.size())
            {
                // `overriding` is not part of an edit: a lane an automation pass is writing keeps the flag it has now
                auto restored = e.automation[i];
                for (auto& lane : restored)
                    for (const auto& now : t.automation)
                        if (now.overriding && now.targetId == lane.targetId)
                            lane.overriding = true;
                t.automation = std::move (restored);
            }
            t.name = e.mix[i].name;
            t.gainDb = e.mix[i].gainDb;
            t.pan = e.mix[i].pan;
            t.width = e.mix[i].width;
            t.mute = e.mix[i].mute;
            t.solo = e.mix[i].solo;
            t.soloIsolate = e.mix[i].soloIsolate;
            t.soloSafe = e.mix[i].soloSafe;
            t.mutePreSends = e.mix[i].mutePreSends;
            t.monitor = e.mix[i].monitor;
        }
        if (e.groupVcaDb.size() == groups.size())
            for (size_t g = 0; g < groups.size(); ++g)
                groups[g].vcaDb = e.groupVcaDb[g];
        masterDb = e.masterDb;
        scenes = e.scenes;
        refreshMonitoringLocked();
        const double rate = tempo.sampleRate;
        tempo = e.tempo;
        tempo.sampleRate = sampleRate > 0.0 ? sampleRate : rate;
        markers = e.markers;
        loopStart = e.loopStart;
        loopEnd = e.loopEnd;
        loopOn = e.loopOn;
        punchOn = e.punchOn;
        punchStart = e.punchStart;
        punchEnd = e.punchEnd;
        metronomeOn = e.metronomeOn;
        releaseStoppedLocked (sounding);
        publishPlaybackSnapshotLocked();
        dirty = true;
        bumpRevision();
    }

    // An empty session under a name: no tracks, no audio pool, the timeline at its defaults. Plugins stop listening to the playhead.
    void newProject (const juce::String& projectName)
    {
        const juce::ScopedLock sl (lock);
        resetEngineStats();   // the engine's counts describe this project, not the one before
        missedBlocks.store (0);
        for (auto& t : tracks)
        {
            if (t->instrument != nullptr && t->instrument->instance != nullptr)
                t->instrument->instance->setPlayHead (nullptr);
            for (auto& s : t->chain)
                if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        }
        tracks.clear();
        refreshMonitoringLocked();
        groups.clear();
        for (auto& s : masterChain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        masterChain.clear();
        pool.clear();
        setSampleRateLocked (0.0);
        tempo = TempoMap();
        masterDb = 0.0f;
        scenes.clear();
        markers.clear();
        loopStart = loopEnd = 0;
        loopOn = false;
        punchOn = false;
        punchStart = punchEnd = 0;
        metronomeOn = false;
        snapOn = true;
        grid = Grid::Quarter;
        layered = true;
        crossfadeMs = 10;
        updateCrossfadeLocked();
        projectFile = juce::File();
        name = projectName.isNotEmpty() ? projectName : "Untitled";
        publishPlaybackSnapshotLocked();
        dirty = false;
        warnings.clear();
        bumpRevision();
    }

    // What the session holds, as the MCP server and the tests read it.
    juce::var describe() const
    {
        const auto seconds = [this] (juce::int64 samples) { return sampleRate > 0.0 ? (double) samples / sampleRate : 0.0; };
        auto* root = new juce::DynamicObject();
        root->setProperty ("name", name);
        root->setProperty ("project_file", projectFile.getFullPathName());
        root->setProperty ("sample_rate", sampleRate);
        root->setProperty ("unsaved_changes", dirty);
        root->setProperty ("master_db", (double) masterDb);

        juce::Array<juce::var> tempoList;
        for (std::size_t i = 0; i < tempo.points.size(); ++i)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("beat", tempo.points[i].beat);
            o->setProperty ("bpm", tempo.points[i].bpm);
            o->setProperty ("ramp", tempo.rampsFrom (i));
            tempoList.add (juce::var (o));
        }
        root->setProperty ("tempo", tempoList);
        root->setProperty ("time_signature", juce::String (tempo.meters.front().numerator) + "/" + juce::String (tempo.meters.front().denominator));
        juce::Array<juce::var> meterList;
        for (const auto& m : tempo.meters)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("bar", m.bar);
            o->setProperty ("numerator", m.numerator);
            o->setProperty ("denominator", m.denominator);
            meterList.add (juce::var (o));
        }
        root->setProperty ("meters", meterList);

        juce::Array<juce::var> markerList;
        int m = 0;
        for (auto& mk : markers)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("index", m++);
            o->setProperty ("name", mk.name);
            o->setProperty ("sample", juce::String (mk.start));
            o->setProperty ("seconds", seconds (mk.start));
            o->setProperty ("lock", mk.beatLocked ? "beats" : "samples");
            markerList.add (juce::var (o));
        }
        root->setProperty ("markers", markerList);

        auto* loop = new juce::DynamicObject();
        loop->setProperty ("start_seconds", seconds (loopStart));
        loop->setProperty ("end_seconds", seconds (loopEnd));
        loop->setProperty ("on", loopOn);
        root->setProperty ("loop", juce::var (loop));
        auto* punch = new juce::DynamicObject();
        punch->setProperty ("on", punchOn);
        punch->setProperty ("start_seconds", seconds (punchStart));
        punch->setProperty ("end_seconds", seconds (punchEnd));
        root->setProperty ("punch", juce::var (punch));
        root->setProperty ("metronome", metronomeOn);
        root->setProperty ("snap", snapOn);
        root->setProperty ("grid", juce::String (gridName (grid)));
        root->setProperty ("layered", layered);
        root->setProperty ("crossfade_ms", crossfadeMs);
        // what the playback has counted: the lock's misses, the timed blocks and those over budget (the engine stats, measureEngine)
        auto* diagnostics = new juce::DynamicObject();
        diagnostics->setProperty ("missed_blocks", (juce::int64) missedBlocks.load());
        diagnostics->setProperty ("blocks_timed", engineStats.whole.blocks);
        diagnostics->setProperty ("over_budget_blocks", engineStats.overBudget);
        diagnostics->setProperty ("parallel_tracks", parallelTracks());
        diagnostics->setProperty ("track_workers", trackWorkers());
        root->setProperty ("playback_diagnostics", juce::var (diagnostics));

        juce::Array<juce::var> groupList;
        int gi = 0;
        for (const auto& g : groups)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("index", gi++);
            o->setProperty ("name", g.name);
            o->setProperty ("colour", g.colour != 0 ? juce::String ("#") + juce::String::toHexString ((juce::int64) (g.colour & 0xFFFFFFu)).paddedLeft ('0', 6).toUpperCase() : juce::String ("auto"));
            o->setProperty ("active", g.active);
            o->setProperty ("gain", g.gain);
            o->setProperty ("mute", g.mute);
            o->setProperty ("solo", g.solo);
            o->setProperty ("arm", g.arm);
            o->setProperty ("vca_db", (double) g.vcaDb);
            groupList.add (juce::var (o));
        }
        root->setProperty ("groups", groupList);

        juce::Array<juce::var> list;
        int i = 0;
        for (auto& t : tracks)
        {
            auto* o = new juce::DynamicObject();
            o->setProperty ("index", i++);
            o->setProperty ("name", t->name);
            o->setProperty ("kind", t->isBus() ? "bus" : (t->kind == TrackKind::Midi ? "midi" : "audio"));
            o->setProperty ("outputTrack", t->outputTrack);
            o->setProperty ("is_midi", t->isMidi);
            o->setProperty ("audio_found", ! t->clips.empty() && std::all_of (t->clips.begin(), t->clips.end(), [] (const Clip& c) { return c.audio != nullptr; }));
            o->setProperty ("playlist", t->playingPlaylistName());
            {
                juce::Array<juce::var> names;
                for (const auto& n : t->playlistNames()) names.add (juce::var (n));
                o->setProperty ("playlists", names);
            }
            o->setProperty ("seconds", seconds (t->length()));
            o->setProperty ("pan", (double) t->pan);
            o->setProperty ("width", (double) t->width);
            o->setProperty ("gain_db", (double) t->gainDb);
            o->setProperty ("mute", t->mute);
            o->setProperty ("solo", t->solo);
            o->setProperty ("solo_isolate", t->soloIsolate);
            o->setProperty ("solo_safe", t->soloSafe);
            o->setProperty ("mute_pre_sends", t->mutePreSends);
            o->setProperty ("latency_samples", t->latency());
            o->setProperty ("frozen", t->frozen);
            o->setProperty ("armed", t->armed);
            o->setProperty ("colour", t->colour != 0 ? juce::String ("#") + juce::String::toHexString ((juce::int64) (t->colour & 0xFFFFFFu)).paddedLeft ('0', 6).toUpperCase() : juce::String ("auto"));
            o->setProperty ("polarity", t->polarity);
            o->setProperty ("monitor", juce::String (monitorName (t->monitor)));
            o->setProperty ("group", t->group);
            o->setProperty ("input_left", t->inputLeft);
            o->setProperty ("input_right", t->inputRight);

            juce::Array<juce::var> sendsList;
            for (int sIdx = 0; sIdx < (int) t->sends.size(); ++sIdx)
            {
                const auto& snd = t->sends[(size_t) sIdx];
                auto* so = new juce::DynamicObject();
                so->setProperty ("index", sIdx);
                so->setProperty ("targetTrack", snd.targetTrack);
                so->setProperty ("levelDb", (double) snd.levelDb);
                so->setProperty ("preFader", snd.preFader);
                so->setProperty ("mute", snd.mute);
                sendsList.add (juce::var (so));
            }
            o->setProperty ("sends", sendsList);

            juce::Array<juce::var> clips;
            int k = 0;
            for (auto& c : t->clips)
            {
                auto* co = new juce::DynamicObject();
                co->setProperty ("index", k++);
                co->setProperty ("name", c.name);
                co->setProperty ("file", c.file.getFullPathName());
                co->setProperty ("start_seconds", seconds (c.start));
                co->setProperty ("offset_seconds", seconds (c.offset));
                co->setProperty ("length_seconds", seconds (c.length));
                co->setProperty ("gain_db", (double) c.gainDb);
                co->setProperty ("fade_in_seconds", seconds (c.fadeIn));
                co->setProperty ("fade_out_seconds", seconds (c.fadeOut));
                co->setProperty ("mute", c.mute);
                co->setProperty ("layer", c.layer);
                co->setProperty ("lock", c.beatLocked ? "beats" : "samples");
                co->setProperty ("take_group", c.takeGroup);
                co->setProperty ("take_index", c.takeIndex);
                co->setProperty ("comp", c.comp);
                if (c.isStretched())
                {
                    co->setProperty ("stretch", c.stretch);
                    co->setProperty ("pitch_semitones", c.pitch);
                    co->setProperty ("warp_points", (juce::int64) c.warp.size());
                    co->setProperty ("source_length_seconds", c.source != nullptr ? seconds (c.source->getNumSamples()) : 0.0);
                }
                if (! c.fx.empty())
                {
                    juce::Array<juce::var> names;
                    for (const auto& fx : c.fx)
                        names.add (fx.plugin);
                    co->setProperty ("effects", names);
                    co->setProperty ("original_file", c.fxOriginal.getFullPathName());
                }
                juce::Array<juce::var> envList;
                for (const auto& p : c.gainEnv)
                {
                    juce::Array<juce::var> pair;
                    pair.add ((double) (p.at - c.offset) / (sampleRate > 0.0 ? sampleRate : 1.0)); // seconds from the clip's start
                    pair.add ((double) p.db);
                    envList.add (juce::var (pair));
                }
                co->setProperty ("gain_envelope", envList);
                clips.add (juce::var (co));
            }
            o->setProperty ("clips", clips);

            juce::Array<juce::var> midiClips;
            int mkIdx = 0;
            for (auto& mc : t->midiClips)
            {
                auto* mco = new juce::DynamicObject();
                mco->setProperty ("index", mkIdx++);
                mco->setProperty ("name", mc.name);
                mco->setProperty ("start_seconds", seconds (mc.start));
                mco->setProperty ("length_seconds", seconds (mc.length));
                mco->setProperty ("mute", mc.mute);
                mco->setProperty ("lock", mc.beatLocked ? "beats" : "samples");
                mco->setProperty ("note_count", (int) mc.notes.size());
                midiClips.add (juce::var (mco));
            }
            o->setProperty ("midi_clips", midiClips);

            if (t->instrument != nullptr)
            {
                auto* inst = new juce::DynamicObject();
                inst->setProperty ("plugin", t->instrument->plugin);
                inst->setProperty ("bypass", t->instrument->bypass);
                inst->setProperty ("missing", t->instrument->instance == nullptr);
                addLicence (*inst, *t->instrument);
                inst->setProperty ("latencySamples", t->instrument->latency());
                inst->setProperty ("maker", t->instrument->instance != nullptr
                                                ? t->instrument->instance->getPluginDescription().manufacturerName
                                                : juce::String());
                if (t->instrument->instance == nullptr)
                    inst->setProperty ("reason", slotProblem (*t->instrument));
                o->setProperty ("instrument", juce::var (inst));
            }

            juce::Array<juce::var> chain;
            int j = 0;
            for (auto& s : t->chain)
            {
                auto* c = new juce::DynamicObject();
                c->setProperty ("index", j++);
                c->setProperty ("plugin", s->plugin);
                c->setProperty ("installed", s->instance != nullptr);
                addLicence (*c, *s);
                if (s->instance == nullptr) c->setProperty ("reason", slotProblem (*s));
                c->setProperty ("bypass", s->bypass);
                c->setProperty ("wet", (double) s->wet);
                c->setProperty ("sidechainTrack", s->sidechainTrack);
                c->setProperty ("sidechain_input", s->instance != nullptr && s->instance->getTotalNumInputChannels() >= 4);
                c->setProperty ("point", s->postFader ? "post" : "pre");
                chain.add (juce::var (c));
            }
            o->setProperty ("chain", chain);
            list.add (juce::var (o));
        }
        root->setProperty ("tracks", list);

        juce::Array<juce::var> masterList;
        int masterIdx = 0;
        for (auto& s : masterChain)
        {
            auto* entry = new juce::DynamicObject();
            entry->setProperty ("index", masterIdx++);
            entry->setProperty ("name", s->plugin);
            entry->setProperty ("maker", s->instance != nullptr ? s->instance->getPluginDescription().manufacturerName : juce::String());
            entry->setProperty ("bypass", s->bypass);
            entry->setProperty ("wet", (double) s->wet);
            entry->setProperty ("latencySamples", s->latency());
            entry->setProperty ("loaded", s->instance != nullptr);
            addLicence (*entry, *s);
            if (s->instance == nullptr) entry->setProperty ("reason", slotProblem (*s));
            masterList.add (juce::var (entry));
        }
        root->setProperty ("masterChain", masterList);

        // the monitor chain: what the headphones hear, not part of the project
        juce::Array<juce::var> monitorList;
        for (auto& s : monitor)
        {
            auto* entry = new juce::DynamicObject();
            entry->setProperty ("plugin", s->plugin);
            entry->setProperty ("bypass", s->bypass);
            entry->setProperty ("wet", (double) s->wet);
            entry->setProperty ("latency_samples", s->latency());
            entry->setProperty ("installed", s->instance != nullptr);
            addLicence (*entry, *s);
            if (s->instance == nullptr) entry->setProperty ("reason", slotProblem (*s));
            monitorList.add (juce::var (entry));
        }
        root->setProperty ("monitor", monitorList);
        root->setProperty ("monitor_bypass", monitorBypass.load());
        return juce::var (root);
    }

    // Tells the model whether a slot's plugin will do anything: `licensed` (false when the user listed it in Settings::unlicensedPlugins),
    // `usable` (installed, licensed and not refused by the stereo check) and, when it is not usable for a licence reason, `licence_warning`.
    // An unlicensed plugin still loads, so without this it would look like a working one.
    void addLicence (juce::DynamicObject& o, const Slot& s) const
    {
        const bool unlicensed = catalog.isUnlicensed (s.plugin);
        o.setProperty ("licensed", ! unlicensed);
        o.setProperty ("usable", s.instance != nullptr && ! unlicensed);
        if (unlicensed)
            o.setProperty ("licence_warning", s.plugin + " is not licensed on this machine: it may pass audio unchanged, output silence or run as a demo. "
                                              "Do not count on its effect; use a licensed alternative.");
    }

    // Why a slot holds no instance, for anything that describes it: a plugin the catalog here does have was refused by the stereo check
    // with the settings it saved; one the catalog does not have is not installed. catalog.has is the very lookup create() used, so the
    // two can never disagree about what is installed.
    juce::String slotProblem (const Slot& s) const
    {
        return catalog.has (s.plugin) ? "cannot run in stereo with its saved settings" : "not installed on this machine";
    }

    // Makes a slot for a plugin. With `state`, the plugin is given those settings. Null, with the reason, if the plugin cannot be made.
    std::unique_ptr<Slot> makeSlot (const juce::String& pluginName, const juce::MemoryBlock* state, juce::String& error, double rate = 0.0, bool allowSidechain = true)
    {
        const double instanceRate = rate > 0.0 ? rate : (sampleRate > 0.0 ? sampleRate : 48000.0);
        std::unique_ptr<juce::AudioPluginInstance> instance;
        try
        {
            // While a project opens (onLoadProgress is set, MainComponent::openProject), a format that must have the message loop running
            // while it makes the instance is asked for it and the loop is pumped until it answers, so the window keeps painting. Any other
            // plugin is made as before, here and on the calling thread; a plugin that throws becomes the reason, not a crash of the load.
            if (onLoadProgress && juce::MessageManager::getInstance()->isThisTheMessageThread() && catalog.needsMessageLoop (pluginName))
            {
                struct Made { std::unique_ptr<juce::AudioPluginInstance> instance; juce::String error; };
                auto made = std::make_shared<Made>();
                olympus::awaitPumped ([this, &pluginName, instanceRate, made] (std::function<void()> done)
                {
                    catalog.createAsync (pluginName, instanceRate, kBlockSize,
                                         [made, done] (std::unique_ptr<juce::AudioPluginInstance> p, const juce::String& problem)
                                         { made->instance = std::move (p); made->error = problem; done(); });
                });
                instance = std::move (made->instance);
                error = made->error;
            }
            else
            {
                instance = catalog.create (pluginName, instanceRate, kBlockSize, error);
            }
        }
        catch (const std::exception& e)
        {
            error = "Cannot create " + pluginName + ": " + e.what();
            return nullptr;
        }
        if (instance == nullptr)
        {
            if (error.isEmpty()) error = "Cannot create " + pluginName;
            return nullptr;
        }
        const double useRate = rate > 0.0 ? rate : (sampleRate > 0.0 ? sampleRate : 48000.0);
        const auto profile = catalog.profileOf (pluginName);
        const bool hasState = state != nullptr && state->getSize() > 0;
        juce::String supports;
        bool runs = false;
        if (profile.prepareBeforeState)
        {
            // A sample player or modeller loads what its state names against the rate and block it was prepared with, so it is set up first;
            // a state that then changes its buses is checked again by a second configure.
            runs = configure (*instance, useRate, false, allowSidechain);
            if (hasState)
            {
                instance->setStateInformation (state->getData(), (int) state->getSize());
                if (! runsStereo (*instance))
                {
                    instance->releaseResources();
                    runs = configure (*instance, useRate, false, allowSidechain);
                }
                // a library loads on the plugin's own thread: while a project opens the loop is pumped (the window keeps painting) until it had its time
                if (profile.settleMs > 0 && onLoadProgress && juce::MessageManager::getInstance()->isThisTheMessageThread())
                {
                    const double until = juce::Time::getMillisecondCounterHiRes() + profile.settleMs;
                    while (juce::Time::getMillisecondCounterHiRes() < until)
                        juce::MessageManager::getInstance()->runDispatchLoopUntil (10);
                }
            }
            supports = layoutWords (*instance);
        }
        else
        {
            // the state goes on before the plugin is set up: a state that changes its buses must be there when the stereo check runs
            if (hasState)
                instance->setStateInformation (state->getData(), (int) state->getSize());
            supports = layoutWords (*instance); // before configure: a refused layout leaves the buses empty
            runs = configure (*instance, useRate, false, allowSidechain);
        }
        if (! runs)
        {
            instance->releaseResources(); // configure set it up and this drops it: as everywhere else, a prepared instance goes released, not straight destroyed
            error = pluginName + " cannot run on a stereo track (it supports " + supports + ")";
            return nullptr;
        }
        auto slot = std::make_unique<Slot>();
        slot->plugin = pluginName;
        slot->dryScratch.setSize (2, kBlockSize, false, true, false);
        instance->setPlayHead (&head);
        slot->instance = std::move (instance);
        slot->watch = &latencyWatch;
        slot->instance->addListener (&latencyWatch);
        slot->listenToParameters();
        slot->cacheParamNames();
        return slot;
    }

    // Message thread (the window's timer): true once after a plugin reported a change of its latency. The caller then calls updateLatencies(),
    // so the tracks' delays and the take compensation follow the new latency.
    bool takeLatencyChange() { return latencyWatch.changed.exchange (false); }

    // The playhead the plugins read (a plugin that listens to the transport sees this one). The audio thread sets it in processBlock, so
    // a plugin never reads the tempo map itself.
    struct Head : juce::AudioPlayHead
    {
        juce::Optional<PositionInfo> getPosition() const override
        {
            PositionInfo info;
            info.setTimeInSamples (position.load());
            info.setIsPlaying (playing.load());
            info.setBpm (bpm.load());
            TimeSignature signature;
            signature.numerator = numerator.load();
            signature.denominator = denominator.load();
            info.setTimeSignature (signature);
            info.setPpqPosition (ppq.load());
            info.setIsLooping (looping.load());
            if (looping.load())
            {
                LoopPoints points;
                points.ppqStart = loopStart.load();
                points.ppqEnd = loopEnd.load();
                info.setLoopPoints (points);
            }
            return info;
        }
        void set (juce::int64 p, bool isPlaying) { position = p; playing = isPlaying; }
        void set (juce::int64 p, bool isPlaying, double bpmNow, double ppqNow) { set (p, isPlaying); bpm = bpmNow; ppq = ppqNow; }
        void setTimeSignature (int num, int den) { numerator = num; denominator = den; }
        void setIsLooping (bool on) { looping = on; }
        void setLoopPoints (double startPpq, double endPpq) { loopStart = startPpq; loopEnd = endPpq; }

        std::atomic<juce::int64> position { 0 };
        std::atomic<bool> playing { false }, looping { false };
        std::atomic<double> bpm { 120.0 }, ppq { 0.0 }, loopStart { 0.0 }, loopEnd { 0.0 };
        std::atomic<int> numerator { 4 }, denominator { 4 };
    };
    Head head;

    void updateLatencies() { const juce::ScopedLock sl (lock); updateLatenciesLocked(); }

    // Message thread: the setting (Settings.h, parallelTracks). On, processBlock runs the scheduler with the workers; off, the serial loop. The
    // two give the same bytes (tests [91]). Takes the lock, so a change lands between two blocks.
    void setParallelTracks (bool on)
    {
        const juce::ScopedLock sl (lock);
        parallelTracksOn.store (on, std::memory_order_relaxed);
        rebuildWorkersLocked();
    }
    bool parallelTracks() const noexcept { return parallelTracksOn.load (std::memory_order_relaxed); }
    // The pool's size (0: none, or the setting is off). The message thread reads it; the pool is rebuilt under the lock.
    int trackWorkers() const noexcept { return workerCountNow.load (std::memory_order_relaxed); }
    // Check hook, read when a pool's workers start: 1 makes the real-time start fail (a plain thread is tried), 2 makes every start fail.
    // The app never sets it; tests [91] do.
    static inline std::atomic<int> workerStartFault { 0 };
    // Message thread, as the device starts (before its callbacks run): the device's workgroup for the workers, and the pool made again with it.
    void setDeviceWorkgroup (juce::AudioWorkgroup&& group)
    {
        const juce::ScopedLock sl (lock);
        nodeWorkers.reset();   // the old workers leave the old workgroup before its token is replaced
        workerCountNow.store (0, std::memory_order_relaxed);
        deviceWorkgroup = std::move (group);
        rebuildWorkersLocked();
    }

    // Message thread, under the lock: every missing plugin of the tracks and of the monitor chain gets another try, since a scan may have found
    // it since. One that now loads takes its slot and is given the saved state the slot kept. Returns how many came back.
    int retryMissing()
    {
        const juce::ScopedLock sl (lock);
        int back = 0;
        const auto retry = [this] (Slot& slot, bool allowSidechain, int& count)
        {
            if (slot.instance != nullptr)
                return;
            juce::String error;
            auto fresh = makeSlot (slot.plugin, &slot.savedState, error, 0.0, allowSidechain);
            if (fresh == nullptr)
                return;
            fresh->stopListeningToParameters();            // the listener is the slot's: it is re-attached to the instance it now holds
            slot.instance = std::move (fresh->instance);   // fresh keeps no instance, so its destructor removes nothing
            slot.watch = fresh->watch;
            slot.paramNames = std::move (fresh->paramNames);
            slot.listenToParameters();
            ++count;
        };
        for (auto& t : tracks)
        {
            if (t->instrument != nullptr)
                retry (*t->instrument, true, back);
            for (auto& s : t->chain)
                retry (*s, true, back);
        }
        for (auto& s : masterChain)
            retry (*s, false, back);
        for (auto& s : monitor)
            retry (*s, false, back);
        if (back > 0)
        {
            updateLatenciesLocked();
            publishPlaybackSnapshotLocked();
        }
        return back;
    }

    bool hasMissingAudio() const
    {
        const juce::ScopedLock sl (lock);
        for (const auto& t : tracks)
            for (const auto* clipList : t->clipLists())
                for (const auto& c : *clipList)
                    if (c.audio == nullptr)
                        return true;
        return false;
    }

    static juce::File findAudioFileByName (const juce::String& fileName, const juce::File& searchRoot, int maxDepth = 3)
    {
        if (fileName.isEmpty() || ! searchRoot.isDirectory() || maxDepth < 0)
            return {};
        for (const auto& f : searchRoot.findChildFiles (juce::File::findFiles, false))
        {
            if (f.existsAsFile() && f.getFileName() == fileName)
                return f;
        }
        if (maxDepth > 0)
        {
            for (const auto& d : searchRoot.findChildFiles (juce::File::findDirectories, false))
            {
                if (d.getFileName().startsWithChar ('.'))
                    continue;
                auto found = findAudioFileByName (fileName, d, maxDepth - 1);
                if (found != juce::File())
                    return found;
            }
        }
        return {};
    }

    std::shared_ptr<const juce::AudioBuffer<float>> loadPooledLocked (const juce::File& file, juce::String& error)
    {
        double targetRate = sampleRate > 0.0 ? sampleRate : 0.0;
        auto buf = pooledAudio (file, targetRate, error);
        if (buf != nullptr && sampleRate <= 0.0 && targetRate > 0.0)
        {
            setSampleRateLocked (targetRate);
            prepareLocked (false);
        }
        return buf;
    }

    void finishRelinkLocked()
    {
        updateLatenciesLocked();
    }

    // Gives `clip` the audio of `newFile`. A stretched clip is rendered again from it with its own stretch; a stretch the new file cannot
    // take is dropped with a line in `warnings`, as a project load does.
    void relinkClipLocked (Clip& clip, const juce::File& newFile, std::shared_ptr<const juce::AudioBuffer<float>> buf)
    {
        // a chain belongs to its render: the same file found elsewhere keeps it, any other file is played as it is, with no effects claimed
        if (! clip.fx.empty() && newFile.getFileName() != clip.file.getFileName())
        {
            clip.fx.clear();
            clip.fxOriginal = juce::File();
        }
        if (buf == nullptr)
            return;
        clip.file = newFile;
        clip.source = nullptr;
        if (clip.isStretched())
        {
            const auto why = stretchProblem (buf->getNumSamples(), sampleRate, clip.stretch, clip.pitch, clip.warp);
            if (why.isEmpty())
            {
                clip.source = buf;
                buf = stretchedAudioLocked (clip, sampleRate);
            }
            else
            {
                warnings.addIfNotAlreadyThere (clip.name + ": the stretch is not used (" + why + ")");
                clip.stretch = 1.0;
                clip.pitch = 0.0;
                clip.stretchFast = false;
                clip.warp.clear();
            }
        }
        const juce::int64 source = (juce::int64) buf->getNumSamples();
        clip.audio = std::move (buf);
        clip.offset = juce::jlimit ((juce::int64) 0, source, clip.offset);
        clip.length = juce::jlimit ((juce::int64) 0, source - clip.offset, clip.length);
        clip.fadeIn = juce::jlimit ((juce::int64) 0, clip.length, clip.fadeIn);
        clip.fadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, clip.length, clip.fadeOut), clip.length - clip.fadeIn);
    }

    int rescanMissingAudioLocked (const juce::File& searchRoot, juce::String& error)
    {
        if (! searchRoot.isDirectory())
        {
            error = "Folder does not exist.";
            return 0;
        }
        int relinked = 0;
        std::map<juce::String, juce::File> foundByName;
        for (auto& t : tracks)
        {
            for (auto* clipList : t->clipLists())
            for (auto& c : *clipList)
            {
                if (c.audio != nullptr)
                    continue;
                const auto fileName = c.file.getFileName();
                if (fileName.isEmpty())
                    continue;
                auto it = foundByName.find (fileName);
                if (it == foundByName.end())
                    it = foundByName.emplace (fileName, findAudioFileByName (fileName, searchRoot)).first;
                if (it->second == juce::File())
                    continue;
                juce::String loadErr;
                auto buf = loadPooledLocked (it->second, loadErr);
                if (buf == nullptr)
                {
                    if (error.isEmpty())
                        error = loadErr;
                    continue;
                }
                relinkClipLocked (c, it->second, std::move (buf));
                ++relinked;
            }
        }
        if (relinked > 0)
        {
            updateLatenciesLocked();
            publishPlaybackSnapshotLocked();
            bumpRevision();
        }
        return relinked;
    }

    int rescanMissingAudio (const juce::File& searchRoot, juce::String& error)
    {
        const juce::ScopedLock sl (lock);
        const int relinked = rescanMissingAudioLocked (searchRoot, error);
        if (relinked > 0)
            pruneResolvedAudioWarningsLocked();
        return relinked;
    }

    void pruneResolvedAudioWarningsLocked()
    {
        juce::StringArray stillMissingNames;
        for (const auto& t : tracks)
            for (const auto* clipList : t->clipLists())
                for (const auto& c : *clipList)
                    if (c.audio == nullptr && c.file.getFileName().isNotEmpty())
                        stillMissingNames.addIfNotAlreadyThere (c.file.getFileName());

        static const char* const kAudioErrorSuffixes[] = {
            " contains no audio.",
            " has an invalid sample rate.",
            " is too long to load.",
            " is longer than two hours.",
            " is truncated or corrupt.",
            " is too long to resample."
        };
        static const juce::String kCannotReadPrefix ("Cannot read the audio file ");

        for (int i = warnings.size() - 1; i >= 0; --i)
        {
            const auto& w = warnings[i];
            if (! w.startsWith ("Track '"))
                continue;
            const int sep = w.indexOf (7, "': ");
            if (sep < 0)
                continue;
            const auto problem = w.substring (sep + 3);
            juce::String warningFileName;
            if (problem.startsWith (kCannotReadPrefix))
            {
                const auto path = problem.substring (kCannotReadPrefix.length());
                warningFileName = path.fromLastOccurrenceOf ("/", false, false).fromLastOccurrenceOf ("\\", false, false);
            }
            else
            {
                for (const char* suffix : kAudioErrorSuffixes)
                {
                    if (problem.endsWith (suffix))
                    {
                        warningFileName = problem.dropLastCharacters ((int) std::strlen (suffix));
                        break;
                    }
                }
            }
            if (warningFileName.isEmpty())
                continue;
            if (! stillMissingNames.contains (warningFileName))
                warnings.remove (i);
        }
    }

private:
    juce::AudioFormatManager formats;
    juce::AudioBuffer<float> masterScratch;  // masterChain's view of a block (channels x kBlockSize), sized here, never in the callback
    juce::AudioBuffer<float> monitorScratch; // the monitor chain's view of a block (kMaxMonitorChannels x kBlockSize), sized here, never in the callback
    juce::AudioBuffer<float> snapshotScratch;
    juce::MidiBuffer midiScratch;
    juce::MidiBuffer snapshotMidiScratch;
    juce::MidiBuffer liveMidiScratch;
    LiveHeld liveHeld;                   // what is held down live, whether or not a track played it (audio thread only)
    juce::MidiBuffer inputMidiScratch;   // the hardware input's events of the block: captured, then appended to liveMidiScratch
    std::array<std::atomic<int>, 2> snapshotReaders {};
    // one per track, sized for 256 tracks: the missed-block fallback runs while another thread holds the lock, so the array cannot be resized there
    std::array<BasicSynth, 256> fallbackSynths {};
    bool lastBlockWasFallback = false;
    size_t lastFallbackTrackCount = 0;
    juce::uint32 trackOrder = 0, lastFallbackTrackOrder = 0;   // raised when a track number may have become another track's (fallbackSynths go by number)
    juce::int64 lastProcessedEnd = -1;
    // false only inside processMonitoringOnly (the stopped pass). Atomic because renderStems and freezeTrack run on the message thread and read
    // it too; they never monitor, because monitoringInput checks rendering() and the frozen flag first, so the value they read does not matter.
    std::atomic<bool> rollingPass { true };
    // requestDelayClear's flags: set by the audio thread, consumed by processBlock under the lock (rolling pass only)
    std::atomic<bool> clearLinesRequest { false }, resetSynthsRequest { false };
    const float* const* liveInputs = nullptr;             // setLiveInputs: the device's inputs of this block, by absolute number
    int liveInputCount = 0, liveInputSamples = 0;
    std::vector<int> cachedTopoOrder;
    std::vector<int> cachedInLat;
    std::vector<int> cachedOutLat;
    int cachedMaxLatency = 0;                 // the longest route (maxLatency), kept for the audio thread
    std::vector<bool> cachedAudibleScratch, cachedPreOnlyScratch;   // preOnly: muted, but its pre-fader sends still sound
    // The scheduler (computeScheduleLocked): the levels in topological order, the tracks that run on the audio thread whatever the workers do,
    // and a flag that the levels are usable (false: a cycle, or levels out of topological order, and the serial loop runs).
    std::vector<std::vector<int>> cachedLevels;
    std::vector<bool> cachedSerialOnly;
    std::vector<char> nodeActive;   // per track, this chunk: its first part rendered (see runNodesOfChunk)
    std::vector<std::vector<int>> cachedLevelParallel;   // per level: its tracks that are not serial-only (the workers' share)
    bool cachedParallelOk = false;
    std::atomic<bool> parallelTracksOn { false };        // the setting (Settings.h parallelTracks), read by the audio thread
    std::atomic<int> workerCountNow { 0 };               // the pool's size, for the stats and describe(); written under lock
    juce::AudioWorkgroup deviceWorkgroup;                // the device's workgroup, joined by the workers (empty: none)
    std::unique_ptr<NodeWorkers> nodeWorkers;            // made and destroyed under lock (rebuildWorkersLocked)

    // The audio pool: a file's buffer, shared by the clips that play it. Held weakly, so a buffer goes when its last clip does.
    // Message thread only; the audio thread never reads it.
    using Pool = std::map<juce::String, std::weak_ptr<const juce::AudioBuffer<float>>>;
    Pool pool;

public: // the stretch cache is read and written by the editor under the lock
    // The stretched audio of a source with these parameters, if a live clip holds one (see StretchCacheEntry).
    std::shared_ptr<const juce::AudioBuffer<float>> findStretched (const std::shared_ptr<const juce::AudioBuffer<float>>& source, double rate, double ratio, double pitch,
                                                                   bool fast, const std::vector<StretchWarp>& warp)
    {
        for (auto it = stretchCache.begin(); it != stretchCache.end();)
        {
            auto alive = it->audio.lock();
            if (alive == nullptr)
            {
                it = stretchCache.erase (it);
                continue;
            }
            const bool sameWarp = it->warp.size() == warp.size()
                                  && std::equal (warp.begin(), warp.end(), it->warp.begin(),
                                                 [] (const StretchWarp& a, const StretchWarp& b) { return a.source == b.source && a.out == b.out; });
            if (it->source.lock() == source && it->rate == rate && it->ratio == ratio && it->pitch == pitch && it->fast == fast && sameWarp)
                return alive;
            ++it;
        }
        return nullptr;
    }

    void rememberStretched (const std::shared_ptr<const juce::AudioBuffer<float>>& source, double rate, double ratio, double pitch, bool fast,
                            const std::vector<StretchWarp>& warp, const std::shared_ptr<const juce::AudioBuffer<float>>& audio)
    {
        for (auto it = stretchCache.begin(); it != stretchCache.end();)
            it = it->audio.expired() ? stretchCache.erase (it) : std::next (it);
        StretchCacheEntry entry;
        entry.source = source;
        entry.rate = rate;
        entry.ratio = ratio;
        entry.pitch = pitch;
        entry.fast = fast;
        entry.warp = warp;
        entry.audio = audio;
        stretchCache.push_back (std::move (entry));
    }

    // The audio of a clip whose source and stretch are set: found in the cache or rendered now. Message thread, with `lock` held.
    std::shared_ptr<const juce::AudioBuffer<float>> stretchedAudioLocked (const Clip& c, double rate)
    {
        if (c.source == nullptr)
            return nullptr;
        if (auto found = findStretched (c.source, rate, c.stretch, c.pitch, c.stretchFast, c.warp))
            return found;
        const auto audio = renderStretched (*c.source, stretchMap (c.source->getNumSamples(), c.stretch, c.warp), c.pitch, c.stretchFast, rate);
        rememberStretched (c.source, rate, c.stretch, c.pitch, c.stretchFast, c.warp, audio);
        return audio;
    }

    std::vector<StretchCacheEntry> stretchCache;
private:

    // The buffer of a file from the pool, or read now at `rate` (0 = the file's own rate, which is then written to `rate`).
    std::shared_ptr<const juce::AudioBuffer<float>> pooledAudio (const juce::File& file, double& rate, juce::String& error)
    {
        if (! std::isfinite (rate) || rate < 0.0)
            rate = 0.0;
        const auto key = file.getFullPathName();
        if (auto it = pool.find (key); it != pool.end())
            if (auto found = it->second.lock())
                return found;
        auto buffer = std::make_shared<juce::AudioBuffer<float>>();
        double got = 0.0;
        if (! readAudio (file, rate, *buffer, got, error))
            return nullptr;
        if (rate <= 0.0)
            rate = got;
        for (auto it = pool.begin(); it != pool.end();)
            it = it->second.expired() ? pool.erase (it) : std::next (it);
        pool[key] = buffer;
        return buffer;
    }

    // Reads a file as two channels at `wantedRate` (0 = keep the file's rate); `rateOut` is the rate of the result.
    bool readAudio (const juce::File& file, double wantedRate, juce::AudioBuffer<float>& out, double& rateOut, juce::String& error)
    {
        const juce::int64 fileSize = file.getSize();
        if (fileSize <= 0) { error = file.getFileName() + " contains no audio."; return false; }
        std::unique_ptr<juce::AudioFormatReader> reader (formats.createReaderFor (file));
        if (reader == nullptr) { error = "Cannot read the audio file " + file.getFullPathName(); return false; }
        if (! std::isfinite (reader->sampleRate) || reader->sampleRate <= 0.0) { error = file.getFileName() + " has an invalid sample rate."; return false; }
        if (reader->numChannels == 0 || reader->lengthInSamples <= 0) { error = file.getFileName() + " contains no audio."; return false; }
        if (reader->lengthInSamples > (juce::int64) std::numeric_limits<int>::max()) { error = file.getFileName() + " is too long to load."; return false; }
        if ((double) reader->lengthInSamples > reader->sampleRate * 3600.0 * limits::kAudioFileHours) { error = file.getFileName() + " is longer than two hours."; return false; }

        const bool isWav = reader->getFormatName() == "WAV file";
        const bool isAiff = reader->getFormatName() == "AIFF file";
        if (isWav || isAiff)
        {
            const juce::int64 minHeader = isWav ? 44 : 54;
            const juce::int64 bytesPerSample = (juce::int64) (reader->bitsPerSample / 8);
            if (reader->bitsPerSample < 8 || (reader->bitsPerSample % 8) != 0 || bytesPerSample <= 0
                || fileSize <= minHeader
                || (juce::int64) reader->numChannels > (fileSize - minHeader) / bytesPerSample)
            {
                error = file.getFileName() + " is truncated or corrupt.";
                return false;
            }
            const juce::int64 frameBytes = (juce::int64) reader->numChannels * bytesPerSample;
            if (reader->lengthInSamples > (fileSize - minHeader) / frameBytes)
            {
                error = file.getFileName() + " is truncated or corrupt.";
                return false;
            }
        }
        else if (reader->lengthInSamples / 8192 > fileSize)
        {
            error = file.getFileName() + " is truncated or corrupt.";
            return false;
        }

        const int len = (int) reader->lengthInSamples;
        juce::AudioBuffer<float> raw (2, len);
        raw.clear();
        if (! reader->read (&raw, 0, len, 0, true, true))
        {
            error = file.getFileName() + " is truncated or corrupt.";
            return false;
        }
        if (reader->numChannels == 1)
            raw.copyFrom (1, 0, raw, 0, 0, len);
        const double rate = (std::isfinite (wantedRate) && wantedRate > 0.0) ? wantedRate : reader->sampleRate;
        rateOut = rate;
        if (std::abs (rate - reader->sampleRate) < 0.5)
        {
            out = std::move (raw);
            return true;
        }
        const double resampledLen = std::ceil ((double) len * (rate / reader->sampleRate));
        if (! std::isfinite (resampledLen) || resampledLen > (double) std::numeric_limits<int>::max())
        {
            error = file.getFileName() + " is too long to resample.";
            return false;
        }
        out = resampled (raw, reader->sampleRate, rate);
        return true;
    }

    // Two channels of `raw` at `fromRate`, as two channels at `toRate` (Lagrange interpolation; the one resampler of the session).
    static juce::AudioBuffer<float> resampled (const juce::AudioBuffer<float>& raw, double fromRate, double toRate)
    {
        const int len = raw.getNumSamples();
        if (len <= 0 || ! (fromRate > 0.0) || ! (toRate > 0.0) || ! std::isfinite (fromRate) || ! std::isfinite (toRate))
            return {};
        const double ratio = fromRate / toRate;
        const double wanted = std::ceil ((double) len / ratio);
        if (! std::isfinite (wanted) || wanted > (double) (std::numeric_limits<int>::max() - 16))
            return {};
        const int outLen = (int) wanted;
        juce::AudioBuffer<float> out (2, outLen);
        for (int ch = 0; ch < 2; ++ch)
        {
            juce::LagrangeInterpolator resampler;
            resampler.process (ratio, raw.getReadPointer (ch), out.getWritePointer (ch), outLen, len, 0);
        }
        return out;
    }

    static juce::File resolveSavedFile (const juce::String& relAttr, const juce::String& pathAttr, const juce::File& base)
    {
        const juce::File relFile = relAttr.isEmpty() ? juce::File()
                                                     : (juce::File::isAbsolutePath (relAttr)
                                                        ? juce::File (relAttr)
                                                        : (base != juce::File() ? base.getChildFile (relAttr) : juce::File()));
        const juce::File absFile = pathAttr.isNotEmpty() && juce::File::isAbsolutePath (pathAttr) ? juce::File (pathAttr) : juce::File();
        if (relFile.existsAsFile())
            return relFile;
        if (absFile.existsAsFile())
            return absFile;
        return absFile != juce::File() ? absFile : relFile;
    }

    // The beat ticks of a beat-locked element. True when it has a valid one (a whole number of ticks, 0 or more, not past the last beat the
    // map allows); an attribute that is not one leaves the element sample-locked and sets `warning`, so the load says so.
    static bool readBeatTicks (const juce::XmlElement& e, juce::int64& ticks, juce::String& warning)
    {
        if (! e.hasAttribute ("beatTicks"))
            return false;
        const auto text = e.getStringAttribute ("beatTicks").trim();
        const bool digits = text.isNotEmpty() && text.length() <= 18 && text.containsOnly ("0123456789");
        if (! digits || text.getLargeIntValue() > (juce::int64) (TempoMap::kMaxBeat * (double) kTicksPerBeat))
        {
            warning = "A beat-locked item has a beatTicks that is not a beat in the tempo map; it is kept in samples.";
            return false;
        }
        ticks = text.getLargeIntValue();
        return true;
    }

    // One clip from a project element. A version 1 track is read as its own clip: the whole file at sample 0.
    // `index` is the clip's place in its track: a clip without a layer attribute (version 3 and older) is on the layer of its index.
    Clip readClip (const juce::XmlElement& e, const juce::File& base, double& rate, bool legacy, const juce::String& trackName, juce::StringArray& problems,
                   int index)
    {
        Clip c;
        c.file = resolveSavedFile (e.getStringAttribute ("file").trim(), e.getStringAttribute ("path").trim(), base);

        c.name = legacy ? c.file.getFileNameWithoutExtension() : e.getStringAttribute ("name", c.file.getFileNameWithoutExtension());
        c.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, e.getStringAttribute ("start", "0").getLargeIntValue());
        c.offset = juce::jlimit ((juce::int64) 0, kMaxSafeSample, e.getStringAttribute ("offset", "0").getLargeIntValue());
        const juce::int64 savedLength = e.getStringAttribute ("length", "-1").getLargeIntValue();
        const double rawGainDb = e.getDoubleAttribute ("gainDb", 0.0);
        c.gainDb = std::isfinite (rawGainDb) ? (float) juce::jlimit (-100.0, 24.0, rawGainDb) : 0.0f;
        c.fadeIn = juce::jmax ((juce::int64) 0, e.getStringAttribute ("fadeIn", "0").getLargeIntValue());
        c.fadeOut = juce::jmax ((juce::int64) 0, e.getStringAttribute ("fadeOut", "0").getLargeIntValue());
        c.mute = e.getBoolAttribute ("mute");
        if (juce::String why; readBeatTicks (e, c.beatTicks, why)) c.beatLocked = true;
        else if (why.isNotEmpty()) problems.add (c.name + ": " + why);
        c.layer = e.getIntAttribute ("layer", index);
        c.takeGroup = juce::jmax (-1, e.getIntAttribute ("takeGroup", -1));
        c.takeIndex = juce::jmax (0, e.getIntAttribute ("takeIndex", 0));
        c.comp = e.getBoolAttribute ("comp", false);
        if (c.takeGroup < 0) { c.takeIndex = 0; c.comp = false; }
        for (auto* pe : e.getChildWithTagNameIterator ("GainPoint"))
        {
            const double db = pe->getDoubleAttribute ("db", 0.0);
            ClipGainPoint p;
            p.at = juce::jlimit ((juce::int64) 0, kMaxSafeSample, pe->getStringAttribute ("at", "0").getLargeIntValue());
            p.db = std::isfinite (db) ? (float) juce::jlimit (-60.0, 12.0, db) : 0.0f;
            c.gainEnv.push_back (p);
        }
        std::stable_sort (c.gainEnv.begin(), c.gainEnv.end(), [] (const ClipGainPoint& a, const ClipGainPoint& b) { return a.at < b.at; });
        // a stretch is read as saved (a missing file keeps it for the next save); it is checked and rendered once the file is read
        c.stretch = e.getDoubleAttribute ("stretch", 1.0);
        c.pitch = e.getDoubleAttribute ("pitch", 0.0);
        c.stretchFast = e.getBoolAttribute ("stretchFast", false);
        for (auto* we : e.getChildWithTagNameIterator ("Warp"))
            c.warp.push_back (StretchWarp { we->getStringAttribute ("source", "0").getLargeIntValue(), we->getStringAttribute ("out", "0").getLargeIntValue() });
        // region effects: the file is the rendered WAV and the chain is kept as saved (nothing is instantiated here, the WAV just plays);
        // a chain with no original, a nameless plugin or more than a chain takes is cut down with a warning, and nothing else is lost
        c.fxOriginal = resolveSavedFile (e.getStringAttribute ("originalFile").trim(), e.getStringAttribute ("originalPath").trim(), base);
        for (auto* fe : e.getChildWithTagNameIterator ("Effect"))
        {
            ClipEffect fx;
            fx.plugin = fe->getStringAttribute ("plugin").trim();
            if (fx.plugin.isEmpty()) { problems.add (c.name + ": an effect with no plugin name is dropped"); continue; }
            if ((int) c.fx.size() >= kMaxEffectsPerClip) { problems.add (c.name + ": more than " + juce::String (kMaxEffectsPerClip) + " effects; the rest are dropped"); break; }
            const auto stateText = fe->getStringAttribute ("state");
            if (stateText.isNotEmpty() && ! fx.state.fromBase64Encoding (stateText))
            {
                fx.state.reset();
                problems.add (c.name + ": the saved settings of " + fx.plugin + " cannot be read; applying the effects again uses its defaults");
            }
            c.fx.push_back (std::move (fx));
        }
        if (c.fx.empty())
            c.fxOriginal = juce::File();
        else if (c.fxOriginal == juce::File())
        {
            problems.add (c.name + ": its effects have no original file, so they are not used; the clip plays its file as it is");
            c.fx.clear();
        }
        else if (! c.fxOriginal.existsAsFile())
            problems.add (c.name + ": its original file " + c.fxOriginal.getFileName() + " is missing; its effects cannot be changed or removed until it is back");

        juce::String problem;
        c.audio = pooledAudio (c.file, rate, problem);
        if (c.audio != nullptr && c.isStretched())
        {
            // a stretch that does not check is dropped with a warning: the clip plays its file as it is, at the saved positions clamped below
            const juce::String why = stretchProblem (c.audio->getNumSamples(), rate, c.stretch, c.pitch, c.warp);
            if (why.isNotEmpty())
            {
                problems.add (c.name + ": the stretch is not used (" + why + ")");
                c.stretch = 1.0;
                c.pitch = 0.0;
                c.stretchFast = false;
                c.warp.clear();
            }
            else
            {
                c.source = c.audio;
                c.audio = stretchedAudioLocked (c, rate);
            }
        }
        if (c.audio != nullptr)
        {
            const juce::int64 source = c.audio->getNumSamples();
            c.offset = juce::jmin (c.offset, source);
            c.length = savedLength < 0 || legacy ? source - c.offset : juce::jlimit ((juce::int64) 0, source - c.offset, savedLength);
        }
        else
        {
            // no audio to take the length from: keep the saved one, capped once the session rate is known
            if (std::isfinite (rate) && rate > 0.0)
            {
                const double maxSamplesD = std::min (rate * 3600.0 * 2.0, (double) std::numeric_limits<juce::int64>::max() / 2.0);
                c.length = juce::jlimit ((juce::int64) 0, (juce::int64) maxSamplesD, savedLength);
            }
            else
            {
                c.length = juce::jmax ((juce::int64) 0, savedLength);
            }
            problems.add ("Track '" + trackName + "': " + problem);
        }
        c.fadeIn = juce::jlimit ((juce::int64) 0, c.length, c.fadeIn);
        c.fadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, c.length, c.fadeOut), c.length - c.fadeIn);
        return c;
    }

    void setSampleRateLocked (double r)
    {
        const bool changed = std::abs (r - sampleRate) > 0.5;
        sampleRate = r;
        if (changed)
            liveLoudness.prepare (r);
        atomicSampleRate.store (r > 0.0 ? r : 44100.0, std::memory_order_relaxed);
        if (r > 0.0)
            tempo.sampleRate = r;
        updateCrossfadeLocked(); // the crossfade is a time, so its length in samples follows the rate
        // the monitor chain is made before the rate may be known: it is set up again for the new one (never by a render, which leaves it alone)
        if (changed && r > 0.0)
            for (auto& s : monitor)
                if (s->instance != nullptr)
                {
                    s->instance->releaseResources();
                    configure (*s->instance, r, false, false);
                    s->instance->reset();
                }
        if (changed)
            bumpRevision();
    }

    // Stereo main buses, optional stereo 2nd input bus (sidechain) kept enabled when stereo-compatible (unless disabled),
    // every other bus disabled, then the rate and the block, then the verdict. Returns false when the plugin does not run stereo
    // as set up here (see runsStereo): it is set up all the same, so a slot that is kept is never handed a buffer after releaseResources().
    bool configure (juce::AudioPluginInstance& p, double rate, bool nonRealtime, bool allowSidechain = true)
    {
        auto base = p.getBusesLayout();
        for (int i = 0; i < base.inputBuses.size(); ++i)
            base.inputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
        for (int i = 0; i < base.outputBuses.size(); ++i)
            base.outputBuses.getReference (i) = i == 0 ? juce::AudioChannelSet::stereo() : juce::AudioChannelSet::disabled();
        bool applied = false;
        if (allowSidechain && base.inputBuses.size() > 1)
        {
            auto withSc = base;
            withSc.inputBuses.getReference (1) = juce::AudioChannelSet::stereo();
            applied = p.setBusesLayout (withSc);
        }
        if (! applied)
            p.setBusesLayout (base); // a refusal is caught by runsStereo, which looks at the layout the plugin ended with
        p.setNonRealtime (nonRealtime);
        p.prepareToPlay (rate, kBlockSize);
        return runsStereo (p);
    }

    // Whether the plugin takes two channels in and out on its main buses (or 0 in for an instrument),
    // with an optional stereo 2nd input bus (sidechain) and no other auxiliary bus enabled.
    static bool runsStereo (const juce::AudioPluginInstance& p)
    {
        const int mainIn = p.getBusCount (true) > 0 ? p.getChannelCountOfBus (true, 0) : 0;
        const int scIn = p.getBusCount (true) > 1 ? p.getChannelCountOfBus (true, 1) : 0;
        const int outputs = p.getTotalNumOutputChannels();
        bool auxOff = true;
        for (int i = 2; i < p.getBusCount (true); ++i) auxOff = auxOff && p.getChannelCountOfBus (true, i) == 0;
        for (int i = 1; i < p.getBusCount (false); ++i) auxOff = auxOff && p.getChannelCountOfBus (false, i) == 0;
        const bool validMainIn = (mainIn == 0 || mainIn == 2);
        const bool validScIn = (scIn == 0) || (mainIn == 2 && scIn == 2);
        return validMainIn && validScIn && outputs == 2 && auxOff;
    }

    // The channels the plugin has, for the refusal's words: "1 in, 1 out".
    static juce::String layoutWords (const juce::AudioPluginInstance& p)
    {
        return juce::String (p.getTotalNumInputChannels()) + " in, " + juce::String (p.getTotalNumOutputChannels()) + " out";
    }

    // A track's buffers before it plays: two channels at the block size (the chain may need more; prepareLocked grows them).
    void makeTrackLocked (Track& t)
    {
        t.scratch.setSize (juce::jmax (2, t.scratch.getNumChannels()), kBlockSize, false, true, false);
        t.busInput.setSize (2, kBlockSize, false, true, false);
        t.postScratch.setSize (2, kBlockSize, false, true, false);
        if (t.isMidi && t.synth == nullptr)
            t.synth = std::make_unique<BasicSynth>();
        if (t.synth != nullptr && sampleRate > 0.0)
            t.synth->prepare (sampleRate);
    }

    void clearDelayRingsLocked()
    {
        for (auto& t : tracks)
        {
            clearDelayLines (*t);
            if (t->synth != nullptr)
                t->synth->reset();
        }
    }

    void writeSlotXml (juce::XmlElement& parent, const juce::String& tagName, const Slot& s) const
    {
        auto* c = parent.createNewChildElement (tagName);
        c->setAttribute ("plugin", s.plugin);
        c->setAttribute ("bypass", s.bypass);
        if (s.postFader)
            c->setAttribute ("postFader", true);
        if (s.wet < 0.9999f)
            c->setAttribute ("wet", (double) s.wet);
        if (s.sidechainTrack >= 0)
            c->setAttribute ("sidechainTrack", s.sidechainTrack);
        c->setAttribute ("state", stateOf (s).toBase64Encoding());
    }

    // Nothing is written without a scene, so a project that has none keeps the bytes it had before scenes existed. The element names differ
    // from the mix's own (Strip, Insert), so no reader of tracks or slots ever takes a scene's for one.
    void writeScenesXml (juce::XmlElement& project) const
    {
        if (scenes.empty())
            return;
        auto* list = project.createNewChildElement ("Scenes");
        const auto insertXml = [] (juce::XmlElement& parent, const char* tag, const SceneInsert& insert)
        {
            auto* e = parent.createNewChildElement (tag);
            e->setAttribute ("plugin", insert.plugin);
            e->setAttribute ("bypass", insert.bypass);
        };
        for (const auto& scene : scenes)
        {
            auto* se = list->createNewChildElement ("Scene");
            se->setAttribute ("name", scene->name);
            se->setAttribute ("masterDb", (double) scene->masterDb);
            for (const auto& insert : scene->masterInserts)
                insertXml (*se, "MasterInsert", insert);
            for (const auto& strip : scene->strips)
            {
                auto* te = se->createNewChildElement ("Strip");
                if (! strip.recorded)
                {
                    te->setAttribute ("absent", true);
                    continue;
                }
                te->setAttribute ("gainDb", (double) strip.gainDb);
                te->setAttribute ("pan", (double) strip.pan);
                if (strip.width != 1.0f)
                    te->setAttribute ("width", (double) strip.width);
                te->setAttribute ("mute", strip.mute);
                te->setAttribute ("solo", strip.solo);
                for (const auto& snd : strip.sends)
                {
                    auto* e = te->createNewChildElement ("Send");
                    e->setAttribute ("targetTrack", snd.targetTrack);
                    e->setAttribute ("levelDb", (double) snd.levelDb);
                    e->setAttribute ("preFader", snd.preFader);
                    e->setAttribute ("mute", snd.mute);
                }
                for (const auto& insert : strip.inserts)
                    insertXml (*te, "Insert", insert);
                if (strip.instrument)
                    insertXml (*te, "Instrument", *strip.instrument);
            }
            for (const auto& vca : scene->vcas)
            {
                auto* e = se->createNewChildElement ("Vca");
                e->setAttribute ("group", vca.group);
                e->setAttribute ("vcaDb", (double) vca.vcaDb);
            }
        }
    }

    // A scene's number: absent is `fallback`; one that is not finite is dropped for `fallback`, one outside the range is clamped to it, and
    // both are said.
    static float readSceneValue (const juce::XmlElement& e, const char* attribute, double low, double high, const juce::String& who,
                                 juce::StringArray& problems)
    {
        const double raw = e.getDoubleAttribute (attribute, 0.0);
        if (! std::isfinite (raw))
        {
            problems.add (who + ": " + attribute + " is not a number and is read as 0.");
            return 0.0f;
        }
        if (raw < low || raw > high)
            problems.add (who + ": " + attribute + " was outside " + juce::String (low) + " to " + juce::String (high) + " and is limited to it.");
        return (float) juce::jlimit (low, high, raw);
    }

    // A track's or a scene strip's width: absent is 1, one that is not a number is read as 1 (never as 0, which is mono), one outside
    // -1..1 is limited to it. Both are said.
    static float readWidth (const juce::XmlElement& e, const juce::String& who, juce::StringArray& problems)
    {
        const double raw = e.getDoubleAttribute ("width", 1.0);
        if (! std::isfinite (raw))
        {
            problems.add (who + ": the width is not a number and is read as 1.");
            return 1.0f;
        }
        if (raw < -1.0 || raw > 1.0)
            problems.add (who + ": the width was outside -1 to 1 and is limited to it.");
        return (float) juce::jlimit (-1.0, 1.0, raw);
    }

    // How many plugins a project file names (instruments, chain slots and the master chain), for the load's progress line.
    static int countSavedPlugins (const juce::XmlElement& xml)
    {
        int n = 0;
        for (auto* e : xml.getChildWithTagNameIterator ("Track"))
        {
            if (e->getChildByName ("Instrument") != nullptr) ++n;
            for (auto* c : e->getChildWithTagNameIterator ("Slot")) { juce::ignoreUnused (c); ++n; }
        }
        if (auto* mc = xml.getChildByName ("MasterChain"))
            for (auto* c : mc->getChildWithTagNameIterator ("Slot")) { juce::ignoreUnused (c); ++n; }
        return n;
    }

    std::unique_ptr<Slot> readSlotXml (const juce::XmlElement& c, double rate, const juce::String& ownerLabel,
                                       juce::StringArray& problems, std::vector<double>& slotPreparedRates)
    {
        juce::MemoryBlock state;
        state.fromBase64Encoding (c.getStringAttribute ("state"));
        juce::String problem;
        const double slotRate = rate > 0.0 ? rate : (sampleRate > 0.0 ? sampleRate : 48000.0);
        const auto pluginName = c.getStringAttribute ("plugin");
        if (onLoadProgress)
            onLoadProgress ({ loadSlotsDone, loadSlotsTotal, pluginName, -1.0 });
        const auto began = juce::Time::getMillisecondCounterHiRes();
        auto slot = makeSlot (pluginName, &state, problem, rate);
        ++loadSlotsDone;
        if (onLoadProgress)
            onLoadProgress ({ loadSlotsDone, loadSlotsTotal, pluginName, juce::Time::getMillisecondCounterHiRes() - began });
        if (slot == nullptr)
        {
            problems.add (ownerLabel + ": " + problem);
            slot = std::make_unique<Slot>();
            slot->plugin = c.getStringAttribute ("plugin");
            slot->savedState = state;
        }
        else
        {
            slotPreparedRates.push_back (slotRate);
        }
        slot->bypass = c.getBoolAttribute ("bypass");
        const double rawWet = c.getDoubleAttribute ("wet", 1.0);
        slot->wet = std::isfinite (rawWet) ? juce::jlimit (0.0f, 1.0f, (float) rawWet) : 1.0f;
        slot->sidechainTrack = juce::jmax (-1, c.getIntAttribute ("sidechainTrack", -1));
        return slot;
    }

    // A track's or group's colour as the project writes it: hex text (RRGGBB, or AARRGGBB with the alpha ignored); absent or empty is 0
    // (automatic). Text that is not hex is reported and ignored, so a bad colour never stops a load.
    static juce::uint32 readColourAttribute (const juce::XmlElement& e, const char* attribute, const juce::String& who, juce::StringArray& problems)
    {
        const auto text = e.getStringAttribute (attribute).trim();
        if (text.isEmpty())
            return 0;
        if (text.length() > 8 || ! text.containsOnly ("0123456789abcdefABCDEF"))
        {
            problems.add (who + ": the colour '" + text + "' is not hex and is ignored.");
            return 0;
        }
        return 0xFF000000u | ((juce::uint32) text.getHexValue64() & 0x00FFFFFFu);
    }

    struct ParsedXml
    {
        double rate = 0.0;
        std::vector<double> slotPreparedRates;
        std::vector<std::unique_ptr<Track>> tracks;
        std::vector<TrackGroup> groups;
        std::vector<std::unique_ptr<Slot>> masterChain;
        TempoMap tempo;
        std::vector<Marker> markers;
        float masterDb = 0.0f;
        std::vector<std::shared_ptr<const Scene>> scenes;
        juce::int64 loopStart = 0;
        juce::int64 loopEnd = 0;
        bool loopOn = false;
        bool punchOn = false;
        juce::int64 punchStart = 0;
        juce::int64 punchEnd = 0;
        bool metronomeOn = false;
        bool snapOn = true;
        Grid grid = Grid::Quarter;
        bool layered = false;   // a project without the attribute (version 3 and older) keeps its clips summed
        int crossfadeMs = 10;
        juce::StringArray problems;
    };

    // The scenes of a project, read after its tracks: a send of a scene must go to a bus of this project, as a live send must.
    static void readScenesXml (const juce::XmlElement& list, ParsedXml& out)
    {
        const int numTracks = (int) out.tracks.size();
        const auto readInsert = [] (const juce::XmlElement& e) { return SceneInsert { e.getStringAttribute ("plugin"), e.getBoolAttribute ("bypass") }; };
        for (auto* se : list.getChildWithTagNameIterator ("Scene"))
        {
            auto scene = std::make_shared<Scene>();
            scene->name = se->getStringAttribute ("name").trim();
            const auto who = "Scene '" + scene->name + "'";
            if (scene->name.isEmpty()) { out.problems.add ("A scene has no name and is dropped."); continue; }
            if (std::any_of (out.scenes.begin(), out.scenes.end(), [&scene] (const auto& s) { return s->name.equalsIgnoreCase (scene->name); }))
            { out.problems.add (who + ": another scene has this name, so this one is dropped."); continue; }
            if ((int) out.scenes.size() >= kMaxScenes)
            { out.problems.add (who + ": a project holds " + juce::String (kMaxScenes) + " scenes at most, so this one is dropped."); continue; }
            scene->masterDb = readSceneValue (*se, "masterDb", -100.0, 12.0, who, out.problems);
            for (auto* e : se->getChildWithTagNameIterator ("MasterInsert"))
                scene->masterInserts.push_back (readInsert (*e));
            for (auto* te : se->getChildWithTagNameIterator ("Strip"))
            {
                const int index = (int) scene->strips.size();
                if (index >= numTracks) { out.problems.add (who + ": it has more tracks than the project, and the extra ones are dropped."); break; }
                SceneStrip strip;
                if (te->getBoolAttribute ("absent"))
                {
                    strip.recorded = false;
                    scene->strips.push_back (std::move (strip));
                    continue;
                }
                strip.gainDb = readSceneValue (*te, "gainDb", -100.0, 12.0, who, out.problems);
                strip.pan = readSceneValue (*te, "pan", -1.0, 1.0, who, out.problems);
                strip.width = readWidth (*te, who, out.problems);
                strip.mute = te->getBoolAttribute ("mute");
                strip.solo = te->getBoolAttribute ("solo");
                for (auto* e : te->getChildWithTagNameIterator ("Send"))
                {
                    AuxSend snd;
                    snd.targetTrack = e->getIntAttribute ("targetTrack", -1);
                    const bool repeated = std::any_of (strip.sends.begin(), strip.sends.end(),
                                                       [&snd] (const AuxSend& other) { return other.targetTrack == snd.targetTrack; });
                    if (repeated || snd.targetTrack == index || ! juce::isPositiveAndBelow (snd.targetTrack, numTracks)
                        || ! out.tracks[(size_t) snd.targetTrack]->isBus())
                    {
                        out.problems.add (who + ": a send to no usable bus is dropped.");
                        continue;
                    }
                    snd.levelDb = readSceneValue (*e, "levelDb", -100.0, 12.0, who, out.problems);
                    snd.preFader = e->getBoolAttribute ("preFader");
                    snd.mute = e->getBoolAttribute ("mute");
                    strip.sends.push_back (snd);
                }
                for (auto* e : te->getChildWithTagNameIterator ("Insert"))
                    strip.inserts.push_back (readInsert (*e));
                if (auto* ie = te->getChildByName ("Instrument"))
                    strip.instrument = readInsert (*ie);
                scene->strips.push_back (std::move (strip));
            }
            for (auto* e : se->getChildWithTagNameIterator ("Vca"))
                scene->vcas.push_back ({ e->getStringAttribute ("group"), readSceneValue (*e, "vcaDb", -100.0, 12.0, who, out.problems) });
            out.scenes.push_back (std::move (scene));
        }
    }

    // The clips and MIDI clips of a track element or of one playlist element: the same reader for both (writeClipsXml writes both). A
    // version 1 track (no Clip child, its own file attribute) is one clip at 0.
    void readClipsXml (const juce::XmlElement& e, const juce::File& baseDir, double& rate, const juce::String& trackName,
                       std::vector<Clip>& clips, std::vector<MidiClip>& midiClips, juce::StringArray& problems)
    {
        const bool legacy = e.getChildByName ("Clip") == nullptr && (e.hasAttribute ("file") || e.hasAttribute ("path"));
        if (legacy)
            clips.push_back (readClip (e, baseDir, rate, true, trackName, problems, 0));
        else
            for (auto* c : e.getChildWithTagNameIterator ("Clip"))
                clips.push_back (readClip (*c, baseDir, rate, false, trackName, problems, (int) clips.size()));

        for (auto* mc : e.getChildWithTagNameIterator ("MidiClip"))
        {
            MidiClip m;
            m.name = mc->getStringAttribute ("name");
            if (const auto same = mc->getStringAttribute ("identity").getLargeIntValue(); same > 0) m.identity.value = (juce::uint64) same; // an undo step's
            m.start = juce::jlimit ((juce::int64) 0, kMaxSafeSample, mc->getStringAttribute ("start", "0").getLargeIntValue());
            m.length = juce::jlimit ((juce::int64) 0, kMaxSafeSample, mc->getStringAttribute ("length", "0").getLargeIntValue());
            m.mute = mc->getBoolAttribute ("mute");
            if (juce::String why; readBeatTicks (*mc, m.beatTicks, why)) m.beatLocked = true;
            else if (why.isNotEmpty()) problems.add (m.name + ": " + why);
            for (auto* ne : mc->getChildWithTagNameIterator ("Note"))
            {
                MidiNote note;
                const double sb = ne->getDoubleAttribute ("startBeat", 0.0);
                const double db = ne->getDoubleAttribute ("durationBeats", 1.0);
                note.startBeat = std::isfinite (sb) ? juce::jlimit (0.0, 1e7, sb) : 0.0;
                note.durationBeats = (std::isfinite (db) && db > 0.0) ? juce::jlimit (1.0 / 64.0, 1e6, db) : 1.0;
                note.pitch = juce::jlimit (0, 127, ne->getIntAttribute ("pitch", 60));
                note.velocity = juce::jlimit (1, 127, ne->getIntAttribute ("velocity", 100));
                note.channel = juce::jlimit (1, 16, ne->getIntAttribute ("channel", 1));
                m.notes.push_back (note);
            }
            for (auto* ce : mc->getChildWithTagNameIterator ("Controller"))
            {
                MidiController c;
                const double b = ce->getDoubleAttribute ("beat", 0.0);
                c.beat = std::isfinite (b) ? juce::jlimit (0.0, 1e7, b) : 0.0;
                for (int k = 0; k < MidiController::kKinds; ++k)
                    if (ce->getStringAttribute ("kind") == MidiController::kindName ((MidiController::Kind) k)) c.kind = (MidiController::Kind) k;
                c.number = juce::jlimit (0, 127, ce->getIntAttribute ("number", 0));
                c.value = c.kind == MidiController::Kind::Bend ? juce::jlimit (-8192, 8191, ce->getIntAttribute ("value", 0))
                                                                : juce::jlimit (0, 127, ce->getIntAttribute ("value", 0));
                c.channel = juce::jlimit (1, 16, ce->getIntAttribute ("channel", 1));
                m.controllers.push_back (c);
            }
            sortControllers (m.controllers);   // a file may hold them in any order; playback needs them in time
            midiClips.push_back (std::move (m));
        }
    }

    // The playlists of one track element (P4). The playing one's clips are the track's direct children, so an active entry's own clips
    // are added to the track's clips rather than dropped. A file that names no active playlist keeps its clips as the playing one, a
    // second active one is made inactive, a blank name gets the smallest free "Playlist N" and a repeated name gets a number after it;
    // each is a warning, and nothing is lost.
    void readPlaylistsXml (const juce::XmlElement& e, Track& t, const juce::File& baseDir, double& rate, juce::StringArray& problems)
    {
        std::vector<Playlist> list;
        std::vector<bool> wantsActive;
        for (auto* pe : e.getChildWithTagNameIterator ("Playlist"))
        {
            Playlist p;
            p.name = pe->getStringAttribute ("name").trim();
            readClipsXml (*pe, baseDir, rate, t.name, p.clips, p.midiClips, problems);
            list.push_back (std::move (p));
            wantsActive.push_back (pe->getBoolAttribute ("active", false));
        }
        if (list.empty())
            return;

        const auto namesOf = [&list] (size_t skip)
        {
            juce::StringArray names;
            for (size_t j = 0; j < list.size(); ++j)
                if (j != skip) names.add (list[j].name);
            return names;
        };
        for (size_t i = 0; i < list.size(); ++i)
        {
            auto names = namesOf (i);
            // only the entries before this one can make it a repeat: the first of two equal names keeps its name
            juce::StringArray earlier;
            for (size_t j = 0; j < i; ++j) earlier.add (list[j].name);
            if (list[i].name.isEmpty())
            {
                const auto named = [&names] { for (int n = 1; ; ++n) if (! names.contains ("Playlist " + juce::String (n), true)) return "Playlist " + juce::String (n); }();
                problems.add ("Track '" + t.name + "': a playlist has no name and is called '" + named + "'.");
                list[i].name = named;
            }
            else if (earlier.contains (list[i].name, true))
            {
                juce::String unique;
                for (int k = 2; unique.isEmpty(); ++k)
                    if (! names.contains (list[i].name + " " + juce::String (k), true)) unique = list[i].name + " " + juce::String (k);
                problems.add ("Track '" + t.name + "': two playlists are called '" + list[i].name + "'; the second is called '" + unique + "'.");
                list[i].name = unique;
            }
        }

        int active = -1, actives = 0;
        for (size_t i = 0; i < list.size(); ++i)
            if (wantsActive[i] && actives++ == 0) active = (int) i;
        if (actives > 1)
            problems.add ("Track '" + t.name + "': more than one playlist is marked active; the first one plays.");
        if (active < 0)
        {
            const auto names = namesOf (list.size());
            const auto named = [&names] { for (int n = 1; ; ++n) if (! names.contains ("Playlist " + juce::String (n), true)) return "Playlist " + juce::String (n); }();
            Playlist playing;
            playing.name = named;
            list.insert (list.begin(), std::move (playing));
            active = 0;
            problems.add ("Track '" + t.name + "': no playlist is marked active; the track's clips play as '" + named + "'.");
        }

        // the playing playlist's own clips (a file that wrote them there) join the track's clips; its entry keeps only the name
        auto& playing = list[(size_t) active];
        if (! playing.clips.empty() || ! playing.midiClips.empty())
            problems.add ("Track '" + t.name + "': the clips of its active playlist '" + playing.name + "' are kept on the track.");
        for (auto& c : playing.clips) t.clips.push_back (std::move (c));
        for (auto& m : playing.midiClips) t.midiClips.push_back (std::move (m));
        playing.clips.clear();
        playing.midiClips.clear();

        t.playlists = std::move (list);
        t.activePlaylist = active;
    }

    ParsedXml parseXml (const juce::XmlElement& xml, const juce::File& baseDir,
                        double initialRate, const juce::String& initialProblem = {})
    {
        ParsedXml out;
        out.rate = initialRate;
        if (initialProblem.isNotEmpty())
            out.problems.add (initialProblem);

        for (auto* e : xml.getChildWithTagNameIterator ("Track"))
        {
            auto t = std::make_unique<Track>();
            t->name = e->getStringAttribute ("name");
            t->colour = readColourAttribute (*e, "colour", "Track '" + t->name + "'", out.problems);
            t->polarity = e->getBoolAttribute ("polarity");
            // an absent or unknown mode is off (a project from before input monitoring has none)
            if (! parseMonitorMode (e->getStringAttribute ("monitor"), t->monitor))
                t->monitor = MonitorMode::Off;
            t->group = juce::jmax (-1, e->getIntAttribute ("group", -1));
            const double trackGain = e->getDoubleAttribute ("gainDb", 0.0);
            const double trackPan = e->getDoubleAttribute ("pan", 0.0);
            // the same range as the fader and Editor::setTrackGain (-100 is silence, +12 the top)
            if (std::isfinite (trackGain) && trackGain > 12.0)
                out.problems.add ("Track '" + t->name + "': the gain was above +12 dB and is set to +12 dB.");
            t->gainDb = std::isfinite (trackGain) ? (float) juce::jlimit (-100.0, 12.0, trackGain) : 0.0f;
            t->pan = std::isfinite (trackPan) ? (float) juce::jlimit (-1.0, 1.0, trackPan) : 0.0f;
            t->width = readWidth (*e, "Track '" + t->name + "'", out.problems);
            t->mute = e->getBoolAttribute ("mute");
            t->solo = e->getBoolAttribute ("solo");
            t->soloIsolate = e->getBoolAttribute ("soloIsolate");
            t->soloSafe = e->getBoolAttribute ("soloSafe");
            t->mutePreSends = e->getBoolAttribute ("mutePreSends", true);
            t->armed = e->getBoolAttribute ("armed");
            t->inputLeft = juce::jmax (0, e->getIntAttribute ("inputLeft", 0));
            t->inputRight = juce::jmax (-1, e->getIntAttribute ("inputRight", 1));
            const auto kindStr = e->getStringAttribute ("kind").trim().toLowerCase();
            if (kindStr == "bus")
            {
                t->kind = TrackKind::Bus;
                t->isMidi = false;
            }
            else if (kindStr == "midi")
            {
                t->kind = TrackKind::Midi;
                t->isMidi = true;
            }
            else if (kindStr == "audio")
            {
                t->kind = TrackKind::Audio;
                t->isMidi = false;
            }
            else
            {
                t->isMidi = e->getBoolAttribute ("isMidi", false);
                t->kind = t->isMidi ? TrackKind::Midi : TrackKind::Audio;
            }
            t->outputTrack = juce::jmax (-1, e->getIntAttribute ("outputTrack", -1));
            t->mixOrder = e->getIntAttribute ("mixOrder", Track::kNoMixOrder);
            for (auto* se : e->getChildWithTagNameIterator ("Send"))
            {
                AuxSend snd;
                snd.targetTrack = se->getIntAttribute ("targetTrack", -1);
                const double rawLvl = se->getDoubleAttribute ("levelDb", 0.0);
                snd.levelDb = std::isfinite (rawLvl) ? (float) juce::jlimit (-100.0, 12.0, rawLvl) : 0.0f;
                snd.preFader = se->getBoolAttribute ("preFader", false);
                snd.mute = se->getBoolAttribute ("mute", false);
                t->sends.push_back (snd);
            }
            t->showAutomation = e->getBoolAttribute ("showAutomation", false);
            t->showTakes = e->getBoolAttribute ("showTakes", false);
            t->activeAutoTarget = e->getStringAttribute ("activeAutoTarget", "volume");
            if (t->activeAutoTarget.isEmpty()) t->activeAutoTarget = "volume";
            if (e->getBoolAttribute ("frozen", false))
            {
                const auto resolved = resolveSavedFile (e->getStringAttribute ("frozenFile").trim(),
                                                        e->getStringAttribute ("frozenPath").trim(), baseDir);
                juce::String problem;
                auto audio = resolved != juce::File() ? pooledAudio (resolved, out.rate, problem) : nullptr;
                if (audio != nullptr)
                {
                    t->frozen = true;
                    t->frozenFile = resolved;
                    t->frozenAudio = std::move (audio);
                }
                else
                {
                    out.problems.add ("Track '" + t->name + "': frozen audio missing"
                                      + (problem.isNotEmpty() ? " (" + problem + ")" : juce::String()) + "; unfrozen.");
                }
            }
            if (t->isMidi)
                t->synth = std::make_unique<BasicSynth>();
            readClipsXml (*e, baseDir, out.rate, t->name, t->clips, t->midiClips, out.problems);
            readPlaylistsXml (*e, *t, baseDir, out.rate, out.problems);

            if (auto* instEl = e->getChildByName ("Instrument"))
                if (! t->isBus())
                    t->instrument = readSlotXml (*instEl, out.rate, "Track '" + t->name + "'", out.problems, out.slotPreparedRates);
            for (auto* c : e->getChildWithTagNameIterator ("Slot"))
            {
                t->chain.push_back (readSlotXml (*c, out.rate, "Track '" + t->name + "'", out.problems, out.slotPreparedRates));
                t->chain.back()->postFader = c->getBoolAttribute ("postFader");   // only a track's chain has an insert point
            }
            for (auto* ae : e->getChildWithTagNameIterator ("AutomationLane"))
            {
                AutomationLane lane;
                lane.targetId = ae->getStringAttribute ("targetId");
                if (lane.targetId.isEmpty()) continue;
                lane.slotIndex = ae->getIntAttribute ("slotIndex", -1);
                lane.paramIndex = ae->getIntAttribute ("paramIndex", -1);
                lane.enabled = ae->getBoolAttribute ("enabled", true);
                // an absent or unknown mode is Read: a file from before F4 plays its lanes as it always did
                if (! parseAutoMode (ae->getStringAttribute ("mode", "read"), lane.mode))
                    lane.mode = AutoMode::Read;
                for (auto* pe : ae->getChildWithTagNameIterator ("Point"))
                {
                    AutoPoint pt;
                    pt.sample = juce::jlimit ((juce::int64) 0, kMaxSafeSample, pe->getStringAttribute ("sample", "0").getLargeIntValue());
                    const double rawVal = pe->getDoubleAttribute ("value", 0.0);
                    pt.value = std::isfinite (rawVal) ? (float) juce::jlimit (0.0, 1.0, rawVal) : 0.0f;
                    pt.curve = (AutoCurveType) juce::jlimit (0, 2, pe->getIntAttribute ("curve", 0));
                    lane.points.push_back (pt);
                }
                std::stable_sort (lane.points.begin(), lane.points.end(),
                                  [] (const AutoPoint& a, const AutoPoint& b) { return a.sample < b.sample; });
                t->automation.push_back (std::move (lane));
            }
            out.tracks.push_back (std::move (t));
        }

        if (auto* mc = xml.getChildByName ("MasterChain"))
            for (auto* c : mc->getChildWithTagNameIterator ("Plugin"))
                out.masterChain.push_back (readSlotXml (*c, out.rate, "Master", out.problems, out.slotPreparedRates));

        if (auto* gs = xml.getChildByName ("Groups"))
            for (auto* ge : gs->getChildWithTagNameIterator ("Group"))
            {
                TrackGroup g;
                g.name = ge->getStringAttribute ("name");
                g.colour = readColourAttribute (*ge, "colour", "Group '" + g.name + "'", out.problems);
                g.active = ge->getBoolAttribute ("active", true);
                g.gain = ge->getBoolAttribute ("gain", true);
                g.mute = ge->getBoolAttribute ("mute", true);
                g.solo = ge->getBoolAttribute ("solo", true);
                g.arm = ge->getBoolAttribute ("arm", true);
                const double vca = ge->getDoubleAttribute ("vcaDb", 0.0);
                if (std::isfinite (vca) && vca > 12.0)
                    out.problems.add ("Group '" + g.name + "': the VCA offset was above +12 dB and is set to +12 dB.");
                g.vcaDb = std::isfinite (vca) ? (float) juce::jlimit (-100.0, 12.0, vca) : 0.0f;
                out.groups.push_back (g);
            }

        const int numTracks = (int) out.tracks.size();
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto& t = *out.tracks[(size_t) ti];
            if (t.group != -1 && ! juce::isPositiveAndBelow (t.group, (int) out.groups.size()))
            {
                out.problems.add ("Track '" + t.name + "': group " + juce::String (t.group) + " does not exist; the track is in no group.");
                t.group = -1;
            }
            if (t.outputTrack >= 0)
            {
                if (t.outputTrack == ti || ! juce::isPositiveAndBelow (t.outputTrack, numTracks) || ! out.tracks[(size_t) t.outputTrack]->isBus())
                {
                    out.problems.add ("Track '" + t.name + "': invalid outputTrack reset to Master.");
                    t.outputTrack = -1;
                }
            }
            std::vector<AuxSend> validSends;
            for (const auto& snd : t.sends)
            {
                if (snd.targetTrack == ti || ! juce::isPositiveAndBelow (snd.targetTrack, numTracks) || ! out.tracks[(size_t) snd.targetTrack]->isBus())
                {
                    out.problems.add ("Track '" + t.name + "': invalid aux send ignored.");
                    continue;
                }
                validSends.push_back (snd);
            }
            t.sends = std::move (validSends);
            for (auto& slot : t.chain)
            {
                if (slot->sidechainTrack >= 0)
                {
                    if (slot->sidechainTrack == ti || ! juce::isPositiveAndBelow (slot->sidechainTrack, numTracks))
                    {
                        out.problems.add ("Track '" + t.name + "': invalid sidechainTrack cleared.");
                        slot->sidechainTrack = -1;
                    }
                }
            }
        }
        // Break any cycles in malformed XML
        for (int ti = 0; ti < numTracks; ++ti)
        {
            auto& t = *out.tracks[(size_t) ti];
            if (t.outputTrack >= 0 && wouldCreateCycleIn (out.tracks, ti, t.outputTrack))
            {
                out.problems.add ("Track '" + t.name + "': routing cycle broken.");
                t.outputTrack = -1;
            }
            for (auto it = t.sends.begin(); it != t.sends.end();)
            {
                const int target = it->targetTrack;
                it->targetTrack = -1; // temporarily unlink to test if adding it creates a cycle
                if (wouldCreateCycleIn (out.tracks, ti, target))
                {
                    out.problems.add ("Track '" + t.name + "': aux send cycle broken.");
                    it = t.sends.erase (it);
                }
                else
                {
                    it->targetTrack = target;
                    ++it;
                }
            }
            for (auto& slot : t.chain)
            {
                if (slot->sidechainTrack >= 0)
                {
                    const int sc = slot->sidechainTrack;
                    slot->sidechainTrack = -1;
                    if (wouldCreateCycleIn (out.tracks, sc, ti))
                        out.problems.add ("Track '" + t.name + "': sidechain cycle broken.");
                    else
                        slot->sidechainTrack = sc;
                }
            }
        }

        if (const auto* list = xml.getChildByName ("Scenes"))
            readScenesXml (*list, out);

        const double capRate = (std::isfinite (out.rate) && out.rate > 0.0) ? out.rate : 48000.0;
        const juce::int64 maxMissingSamples = (juce::int64) std::min (capRate * 3600.0 * 2.0, (double) std::numeric_limits<juce::int64>::max() / 2.0);
        for (auto& t : out.tracks)
            for (auto* clipList : t->clipLists())
                for (auto& c : *clipList)
                    if (c.audio == nullptr)
                    {
                        c.length = juce::jlimit ((juce::int64) 0, maxMissingSamples, c.length);
                        c.fadeIn = juce::jlimit ((juce::int64) 0, c.length, c.fadeIn);
                        c.fadeOut = juce::jmin (juce::jlimit ((juce::int64) 0, c.length, c.fadeOut), c.length - c.fadeIn);
                    }

        std::vector<TempoPoint> points;
        for (auto* p : xml.getChildWithTagNameIterator ("Tempo"))
        {
            const double rawBeat = p->getDoubleAttribute ("beat", 0.0);
            const double rawBpm = p->getDoubleAttribute ("bpm", 120.0);
            if (std::isfinite (rawBeat) && std::isfinite (rawBpm))
                points.push_back ({ juce::jmax (0.0, rawBeat), juce::jlimit (TempoMap::kMinBpm, TempoMap::kMaxBpm, rawBpm), p->getIntAttribute ("ramp", 0) == 1 });
        }
        std::stable_sort (points.begin(), points.end(), [] (const TempoPoint& a, const TempoPoint& b) { return a.beat < b.beat; });
        if (points.empty() || points.front().beat > TempoMap::kBeatEps)
            points.insert (points.begin(), { 0.0, points.empty() ? 120.0 : points.front().bpm });
        out.tempo.points.clear();
        for (const auto& p : points)
            if (out.tempo.points.empty() || p.beat > out.tempo.points.back().beat + TempoMap::kBeatEps)
                out.tempo.points.push_back (p);
        out.tempo.meters.assign (1, MeterPoint { 1, 4, 4 });
        out.tempo.setSignature (juce::jlimit (1, 32, xml.getIntAttribute ("tsNum", 4)), xml.getIntAttribute ("tsDen", 4));
        // a meter after the first is on a bar line from bar 2, valid, and after the one before it; anything else is dropped
        for (auto* m : xml.getChildWithTagNameIterator ("Meter"))
        {
            const int bar = m->getIntAttribute ("bar", 0), num = m->getIntAttribute ("num", 0), den = m->getIntAttribute ("den", 0);
            if (bar < 2 || bar <= out.tempo.meters.back().bar)
                out.problems.add (juce::String ("A time signature at bar ") + juce::String (bar) + " is out of order and is dropped.");
            else if (num < 1 || num > 32 || ! TempoMap::validDenominator (den))
                out.problems.add (juce::String ("A time signature at bar ") + juce::String (bar) + " is not valid and is dropped.");
            else
                out.tempo.meters.push_back ({ bar, num, den });
        }

        for (auto* m : xml.getChildWithTagNameIterator ("Marker"))
        {
            Marker mk { m->getStringAttribute ("name"),
                        juce::jlimit ((juce::int64) 0, kMaxSafeSample, m->getStringAttribute ("sample", "0").getLargeIntValue()) };
            if (juce::String why; readBeatTicks (*m, mk.beatTicks, why)) mk.beatLocked = true;
            else if (why.isNotEmpty()) out.problems.add (mk.name + ": " + why);
            out.markers.push_back (mk);
        }
        std::stable_sort (out.markers.begin(), out.markers.end(), [] (const Marker& a, const Marker& b) { return a.start < b.start; });

        // the same range as the fader and Editor::setMasterDb (-100 is silence, +12 the top)
        const double savedMasterDb = xml.getDoubleAttribute ("masterDb", 0.0);
        if (! std::isfinite (savedMasterDb))
        {
            out.masterDb = 0.0f;
        }
        else
        {
            if (savedMasterDb > 12.0)
                out.problems.add ("The master gain was above +12 dB and is set to +12 dB.");
            out.masterDb = (float) juce::jlimit (-100.0, 12.0, savedMasterDb);
        }
        out.loopStart = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("loopStart", "0").getLargeIntValue());
        out.loopEnd = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("loopEnd", "0").getLargeIntValue());
        out.loopOn = xml.getBoolAttribute ("loopOn") && out.loopEnd > out.loopStart;
        // a punch range that is empty or negative is no range: it stays off (Editor::setPunch refuses it too)
        out.punchStart = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("punchStart", "0").getLargeIntValue());
        out.punchEnd = juce::jlimit ((juce::int64) 0, kMaxSafeSample, xml.getStringAttribute ("punchEnd", "0").getLargeIntValue());
        out.punchOn = xml.getBoolAttribute ("punchOn") && out.punchEnd > out.punchStart;
        out.metronomeOn = xml.getBoolAttribute ("metronome");
        out.snapOn = xml.getBoolAttribute ("snap", true);
        out.grid = (Grid) juce::jlimit (0, 5, xml.getIntAttribute ("grid", (int) Grid::Quarter));
        out.layered = xml.getBoolAttribute ("layered", false);
        out.punchOn = out.punchOn && out.layered; // a punch needs layers (Editor::setPunch): a file that is not layered loads with it off
        out.crossfadeMs = juce::jlimit (0, 2000, xml.getIntAttribute ("crossfadeMs", 10));
        return out;
    }

    void clearProjectPlayheadsLocked()
    {
        for (auto& t : tracks)
        {
            if (t->instrument != nullptr && t->instrument->instance != nullptr)
                t->instrument->instance->setPlayHead (nullptr);
            for (auto& s : t->chain)
                if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
        }
        for (auto& s : masterChain)
            if (s->instance != nullptr) s->instance->setPlayHead (nullptr);
    }

    void attachProjectPlayheadsLocked()
    {
        for (auto& t : tracks)
        {
            if (t->instrument != nullptr && t->instrument->instance != nullptr)
                t->instrument->instance->setPlayHead (&head);
            for (auto& s : t->chain)
                if (s->instance != nullptr) s->instance->setPlayHead (&head);
        }
        for (auto& s : masterChain)
            if (s->instance != nullptr) s->instance->setPlayHead (&head);
    }

    static void ensureSlotDryScratch (Slot& s)
    {
        if (s.dryScratch.getNumChannels() < 2 || s.dryScratch.getNumSamples() < kBlockSize)
            s.dryScratch.setSize (2, kBlockSize, false, true, false);
    }

    static bool wouldCreateCycleIn (const std::vector<std::unique_ptr<Track>>& trackList, int fromTrack, int toTrack)
    {
        const int n = (int) trackList.size();
        if (fromTrack == toTrack) return true;
        if (! juce::isPositiveAndBelow (fromTrack, n) || ! juce::isPositiveAndBelow (toTrack, n)) return false;
        std::vector<bool> visited ((size_t) n, false);
        std::vector<int> stack { toTrack };
        visited[(size_t) toTrack] = true;
        while (! stack.empty())
        {
            const int u = stack.back();
            stack.pop_back();
            if (u == fromTrack) return true;
            const auto& t = *trackList[(size_t) u];
            auto push = [&] (int next)
            {
                if (juce::isPositiveAndBelow (next, n) && ! visited[(size_t) next])
                {
                    visited[(size_t) next] = true;
                    stack.push_back (next);
                }
            };
            if (t.outputTrack >= 0) push (t.outputTrack);
            for (const auto& snd : t.sends)
                if (snd.targetTrack >= 0) push (snd.targetTrack);
            for (int v = 0; v < n; ++v)
                for (const auto& s : trackList[(size_t) v]->chain)
                    if (s->sidechainTrack == u) push (v);
        }
        return false;
    }

    bool wouldCreateCycleLocked (int fromTrack, int toTrack) const
    {
        return wouldCreateCycleIn (tracks, fromTrack, toTrack);
    }

    void computeRoutingLocked (std::vector<int>& order, std::vector<int>& inLat, std::vector<int>& outLat) const
    {
        const int n = (int) tracks.size();
        order.clear();
        inLat.assign ((size_t) n, 0);
        outLat.assign ((size_t) n, 0);
        if (n == 0)
            return;

        std::vector<int> inDegree ((size_t) n, 0);
        std::vector<std::vector<int>> adj ((size_t) n);
        auto addEdge = [&] (int u, int v)
        {
            if (u >= 0 && u < n && v >= 0 && v < n && u != v)
            {
                adj[(size_t) u].push_back (v);
                ++inDegree[(size_t) v];
            }
        };
        // enumerated in the mix order, not the list's, so that moving a track in the list leaves the order of the sums as it was
        const auto listed = mixOrderLocked();
        for (int i : listed)
        {
            const auto& t = *tracks[(size_t) i];
            if (t.outputTrack >= 0)
                addEdge (i, t.outputTrack);
            for (const auto& s : t.sends)
                if (s.targetTrack >= 0)
                    addEdge (i, s.targetTrack);
            for (const auto& slot : t.chain)
                if (slot->sidechainTrack >= 0)
                    addEdge (slot->sidechainTrack, i);
        }
        std::vector<int> queue;
        queue.reserve ((size_t) n);
        for (int i : listed)
            if (inDegree[(size_t) i] == 0)
                queue.push_back (i);
        for (size_t headIdx = 0; headIdx < queue.size(); ++headIdx)
        {
            const int u = queue[headIdx];
            order.push_back (u);
            for (int v : adj[(size_t) u])
                if (--inDegree[(size_t) v] == 0)
                    queue.push_back (v);
        }
        if ((int) order.size() < n)
        {
            std::vector<bool> seen ((size_t) n, false);
            for (int u : order) seen[(size_t) u] = true;
            for (int i : listed)
                if (! seen[(size_t) i])
                    order.push_back (i);
        }

        for (int u : order)
        {
            const auto& t = *tracks[(size_t) u];
            outLat[(size_t) u] = inLat[(size_t) u] + t.latency();
            if (t.outputTrack >= 0 && t.outputTrack < n)
                inLat[(size_t) t.outputTrack] = juce::jmax (inLat[(size_t) t.outputTrack], outLat[(size_t) u]);
            for (const auto& s : t.sends)
                if (s.targetTrack >= 0 && s.targetTrack < n)
                    inLat[(size_t) s.targetTrack] = juce::jmax (inLat[(size_t) s.targetTrack], outLat[(size_t) u]);
        }
    }

    template <typename TrackVec, typename OrderVec>
    // outPreOnly: the muted tracks that still run for their pre-fader sends (mutePreSends off); never true together with outAudible.
    static void computeAudibility (const TrackVec& trackList, const OrderVec& topoOrder, std::vector<bool>& outAudible,
                                   std::vector<bool>& outPreOnly)
    {
        const int n = (int) trackList.size();
        if ((int) outPreOnly.size() != n)
            outPreOnly.assign ((size_t) n, false);
        else
            std::fill (outPreOnly.begin(), outPreOnly.end(), false);
        if ((int) outAudible.size() != n)
            outAudible.assign ((size_t) n, false);
        else
            std::fill (outAudible.begin(), outAudible.end(), false);
        if (n == 0)
            return;

        auto getTrack = [&trackList] (int idx) -> const auto&
        {
            if constexpr (std::is_same_v<std::decay_t<decltype (trackList[(size_t) idx])>, std::unique_ptr<Track>>)
                return *trackList[(size_t) idx];
            else
                return trackList[(size_t) idx];
        };

        // muted, keeps its pre-fader sends and has one that sounds: it can be a source for those buses
        auto keepsPre = [n] (const auto& t)
        {
            if (! t.mute || t.mutePreSends)
                return false;
            for (const auto& snd : t.sends)
                if (snd.preFader && ! snd.mute && juce::isPositiveAndBelow (snd.targetTrack, n))
                    return true;
            return false;
        };
        // a signal arrives at `target`: an unmuted bus is heard, a muted one may still pass it to its pre-fader sends
        auto open = [&] (int target)
        {
            if (! getTrack (target).mute)
                outAudible[(size_t) target] = true;
            else if (keepsPre (getTrack (target)))
                outPreOnly[(size_t) target] = true;
        };
        auto active = [&] (int i) { return outAudible[(size_t) i] || outPreOnly[(size_t) i]; };

        bool anySolo = false;
        for (int i = 0; i < n; ++i)
            if (getTrack (i).solo) { anySolo = true; break; }

        if (! anySolo)
        {
            for (int i = 0; i < n; ++i)
            {
                outAudible[(size_t) i] = ! getTrack (i).mute;
                outPreOnly[(size_t) i] = keepsPre (getTrack (i));
            }
            return;
        }

        for (int i = 0; i < n; ++i)
        {
            const auto& t = getTrack (i);
            outAudible[(size_t) i] = ! t.mute && t.solo;
            outPreOnly[(size_t) i] = t.solo && keepsPre (t);
        }
        // Upstream propagation: if a soloed bus is active, unmuted tracks feeding it become audible
        for (int idx = (int) topoOrder.size() - 1; idx >= 0; --idx)
        {
            const int u = topoOrder[(size_t) idx];
            if (! juce::isPositiveAndBelow (u, n)) continue;
            const auto& t = getTrack (u);
            const bool preOnly = keepsPre (t);
            if ((t.mute && ! preOnly) || active (u)) continue;
            bool feedsActiveBus = false;
            if (! preOnly && juce::isPositiveAndBelow (t.outputTrack, n) && active (t.outputTrack))
                feedsActiveBus = true;
            if (! feedsActiveBus)
            {
                for (const auto& snd : t.sends)
                    if (! snd.mute && (snd.preFader || ! preOnly) && juce::isPositiveAndBelow (snd.targetTrack, n) && active (snd.targetTrack))
                        { feedsActiveBus = true; break; }
            }
            if (feedsActiveBus)
            {
                if (preOnly)
                    outPreOnly[(size_t) u] = true;
                else
                    outAudible[(size_t) u] = true;
            }
        }
        // Isolated tracks join after the walk upstream, so an isolated bus does not open the tracks that feed it; the walk below still opens
        // the buses they feed.
        for (int i = 0; i < n; ++i)
            if (getTrack (i).soloIsolate)
                open (i);
        // Downstream propagation: if an active track routes/sends to an unmuted bus, that bus becomes audible
        for (int u : topoOrder)
        {
            if (! juce::isPositiveAndBelow (u, n) || ! active (u)) continue;
            const auto& t = getTrack (u);
            const bool preOnly = outPreOnly[(size_t) u];
            if (! preOnly && juce::isPositiveAndBelow (t.outputTrack, n))
                open (t.outputTrack);
            for (const auto& snd : t.sends)
                if (! snd.mute && (snd.preFader || ! preOnly) && juce::isPositiveAndBelow (snd.targetTrack, n))
                    open (snd.targetTrack);
        }
    }

    void computeTrackAudibilityLocked (std::vector<bool>& outAudible, std::vector<bool>& outPreOnly) const
    {
        if (cachedTopoOrder.size() == tracks.size())
        {
            computeAudibility (tracks, cachedTopoOrder, outAudible, outPreOnly);
            return;
        }
        std::vector<int> order, inLat, outLat;
        computeRoutingLocked (order, inLat, outLat);
        computeAudibility (tracks, order, outAudible, outPreOnly);
    }

    void prepareLocked (bool nonRealtime)
    {
        const double rate = sampleRate > 0.0 ? sampleRate : 48000.0;
        for (auto& t : tracks)
        {
            t->busInput.setSize (2, kBlockSize, false, true, false);
            t->postScratch.setSize (2, kBlockSize, false, true, false);
            if (t->isMidi && t->synth == nullptr)
                t->synth = std::make_unique<BasicSynth>();
            if (t->synth != nullptr && sampleRate > 0.0)
            {
                t->synth->prepare (sampleRate);
                t->synth->reset();
            }
            t->activeNotes.reset();
            t->pendingNoteFlush = false;
            t->releasedNotes.reset();
            t->releasedChannels = 0;
            t->live = {};
            if (t->instrument != nullptr)
            {
                ensureSlotDryScratch (*t->instrument);
                if (t->instrument->instance != nullptr)
                {
                    t->instrument->instance->releaseResources();
                    configure (*t->instrument->instance, rate, nonRealtime, true);
                    t->instrument->instance->reset();
                }
            }
            for (auto& s : t->chain)
            {
                ensureSlotDryScratch (*s);
                if (s->instance != nullptr)
                {
                    s->instance->releaseResources();
                    configure (*s->instance, rate, nonRealtime, true);
                    s->instance->reset();
                }
            }
        }
        for (auto& s : masterChain)
        {
            ensureSlotDryScratch (*s);
            if (s->instance != nullptr)
            {
                s->instance->releaseResources();
                configure (*s->instance, rate, nonRealtime, false);
                s->instance->reset();
                s->instance->setPlayHead (&head);
            }
        }
        for (auto& s : monitor)
            ensureSlotDryScratch (*s);
        masterScratch.setSize (2, kBlockSize, false, true, false);
        monitorScratch.setSize (kMaxMonitorChannels, kBlockSize, false, true, false);
        updateLatenciesLocked();
        clearDelayRingsLocked();
    }

    // How long each track is delayed in real time so the tracks stay aligned with each other (the one with the most latency is not).
    void updateLatenciesLocked()
    {
        computeRoutingLocked (cachedTopoOrder, cachedInLat, cachedOutLat);
        cachedAudibleScratch.assign (tracks.size(), false);
        cachedPreOnlyScratch.assign (tracks.size(), false);
        int most = 0;
        for (int lat : cachedOutLat) most = juce::jmax (most, lat);
        cachedMaxLatency = most;
        computeScheduleLocked();

        for (size_t i = 0; i < tracks.size(); ++i)
        {
            auto& t = tracks[i];
            t->busInput.setSize (2, kBlockSize, false, true, false);
            // a node's own MIDI scratch, sized here so the audio thread never grows it (the same size as the serial one it replaces)
            t->midi.ensureSize (32768);
            // the buffer the chain runs in has the channels of its widest plugin (two at least), so no plugin is handed more than it owns
            int channels = 2;
            if (t->instrument != nullptr)
            {
                ensureSlotDryScratch (*t->instrument);
                if (t->instrument->instance != nullptr)
                    channels = juce::jmax (channels, t->instrument->instance->getTotalNumInputChannels(), t->instrument->instance->getTotalNumOutputChannels());
            }
            for (auto& s : t->chain)
            {
                ensureSlotDryScratch (*s);
                if (s->instance != nullptr)
                    channels = juce::jmax (channels, s->instance->getTotalNumInputChannels(), s->instance->getTotalNumOutputChannels());
            }
            if (channels != t->scratch.getNumChannels())
                t->scratch.setSize (channels, kBlockSize, false, true, false);
            t->postScratch.setSize (t->hasPostFader() ? channels : 2, kBlockSize, false, true, false);   // no change, no reallocation
            // Each route is compensated on its own: the main output to the bus it feeds (that bus's input latency) or to Master (the longest
            // route), each send to its bus. A route's line keeps its samples while its delay does not change (DelayLine::setDelay).
            const bool toBus = t->outputTrack >= 0 && t->outputTrack < (int) tracks.size() && tracks[(size_t) t->outputTrack]->isBus();
            const int mainTargetLat = toBus ? cachedInLat[(size_t) t->outputTrack] : most;
            t->mainDelay.setDelay (mainTargetLat - cachedOutLat[i]);
            // A send keeps the line it had only while it feeds the same bus from the same point; a new send, or one whose route changed, gets a
            // silent line. Lines are matched by the bus's Track object, not its index (removeTrack shifts indices), so a line of another bus is never taken.
            std::vector<DelayLine> lines (t->sends.size());
            std::vector<const Track*> lineBus (t->sends.size(), nullptr);
            std::vector<bool> linePre (t->sends.size(), false);
            std::vector<bool> taken (t->sendDelays.size(), false);
            for (size_t si = 0; si < t->sends.size(); ++si)
            {
                const auto& snd = t->sends[si];
                lineBus[si] = (snd.targetTrack >= 0 && snd.targetTrack < (int) tracks.size()) ? tracks[(size_t) snd.targetTrack].get() : nullptr;
                linePre[si] = snd.preFader;
                for (size_t j = 0; j < t->sendDelays.size() && j < t->sendLineBus.size(); ++j)
                {
                    if (! taken[j] && t->sendLineBus[j] == lineBus[si] && t->sendLinePreFader[j] == snd.preFader)
                    {
                        lines[si] = std::move (t->sendDelays[j]);
                        taken[j] = true;
                        break;
                    }
                }
            }
            t->sendDelays = std::move (lines);
            t->sendLineBus = std::move (lineBus);
            t->sendLinePreFader = std::move (linePre);
            for (size_t si = 0; si < t->sends.size(); ++si)
            {
                const int target = t->sends[si].targetTrack;
                const bool busTarget = target >= 0 && target < (int) tracks.size() && tracks[(size_t) target]->isBus();
                // a pre-fader send taps before the post-fader slots, so it is that much less late than the output and waits that much longer
                t->sendDelays[si].setDelay (busTarget ? cachedInLat[(size_t) target] - cachedOutLat[i] + (t->sends[si].preFader ? t->postLatency() : 0) : 0);
            }
        }
        int masterChannels = 2;
        for (auto& s : masterChain)
        {
            ensureSlotDryScratch (*s);
            if (s->instance != nullptr)
                masterChannels = juce::jmax (masterChannels, s->instance->getTotalNumInputChannels(), s->instance->getTotalNumOutputChannels());
        }
        for (auto& s : monitor)
            ensureSlotDryScratch (*s);
        if (masterChannels != masterScratch.getNumChannels() || masterScratch.getNumSamples() != kBlockSize)
            masterScratch.setSize (masterChannels, kBlockSize, false, true, false);
        bumpRevision();
    }

    // Message thread, under `lock`, after computeRoutingLocked: the scheduler's levels. A node is one level after every track it feeds (its output
    // and its sends) and after its sidechain sources, so the nodes of one level depend on nothing in that level. The levels hold the tracks in
    // topological order (Kahn's queue is sorted by longest path), which keeps the destinations' adds in the serial loop's order.
    void computeScheduleLocked()
    {
        const int n = (int) tracks.size();
        cachedLevels.clear();
        cachedSerialOnly.assign ((size_t) n, false);
        nodeActive.assign ((size_t) n, 0);
        cachedLevelParallel.clear();
        for (int i = 0; i < n; ++i)
            cachedSerialOnly[(size_t) i] = sharesPluginState (*tracks[(size_t) i]);
        cachedParallelOk = n > 0 && (int) cachedTopoOrder.size() == n;
        if (! cachedParallelOk)
            return;

        std::vector<std::vector<int>> successors ((size_t) n);
        auto addEdge = [&] (int u, int v)
        {
            if (u >= 0 && u < n && v >= 0 && v < n && u != v)
                successors[(size_t) u].push_back (v);
        };
        for (int i = 0; i < n; ++i)
        {
            const auto& t = *tracks[(size_t) i];
            if (t.outputTrack >= 0)
                addEdge (i, t.outputTrack);
            for (const auto& s : t.sends)
                if (s.targetTrack >= 0)
                    addEdge (i, s.targetTrack);
            for (const auto& slot : t.chain)
                if (slot->sidechainTrack >= 0)
                    addEdge (slot->sidechainTrack, i);
        }
        std::vector<int> level ((size_t) n, 0);
        for (int u : cachedTopoOrder)
            for (int v : successors[(size_t) u])
                level[(size_t) v] = juce::jmax (level[(size_t) v], level[(size_t) u] + 1);
        int previous = 0;
        for (int u : cachedTopoOrder)
        {
            if (level[(size_t) u] < previous)
            {
                cachedParallelOk = false;
                cachedLevels.clear();
                return;
            }
            previous = level[(size_t) u];
            if ((int) cachedLevels.size() <= previous)
                cachedLevels.resize ((size_t) previous + 1);
            cachedLevels[(size_t) previous].push_back (u);
        }
        cachedLevelParallel.resize (cachedLevels.size());
        for (size_t L = 0; L < cachedLevels.size(); ++L)
            for (int u : cachedLevels[L])
                if (! cachedSerialOnly[(size_t) u])
                    cachedLevelParallel[L].push_back (u);
    }

    // Message thread (the setting, the device's start and the message thread's stats), under `lock`: the pool is made when parallelTracks is on
    // and the device has a worker count, and joined (destroyed) otherwise. The audio thread's try-lock misses a block while it is rebuilt.
    void rebuildWorkersLocked()
    {
        nodeWorkers.reset();
        workerCountNow.store (0, std::memory_order_relaxed);
        if (! parallelTracksOn.load (std::memory_order_relaxed))
            return;
        // one thread is the audio thread's; the rest are capped so a small machine is not overrun
        const int count = juce::jlimit (0, 7, juce::SystemStats::getNumCpus() - 1);
        if (count <= 0)
            return;
        nodeWorkers = std::make_unique<NodeWorkers> (*this, count, &deviceWorkgroup, sampleRate > 0.0 ? sampleRate : 48000.0);
        workerCountNow.store (nodeWorkers->workerCount(), std::memory_order_relaxed);   // the workers that started (none: the caller runs every node)
    }

    // The tracks whose plugins share state between instances run on the audio thread, in the serial order, whatever the workers do: Hestia's
    // instances read each other through a process-wide bus (plugins/hestia/Source/DSP/Bus.h) and Iris' through a process-wide peer ring
    // (plugins/iris/Source/DSP/Peers.h). Matched by the plugin's catalog name; a new plugin with the same kind of state is added here.
    static bool sharesPluginState (const Track& t)
    {
        auto shares = [] (const Slot& s) { return s.plugin.containsIgnoreCase ("Hestia") || s.plugin.containsIgnoreCase ("Iris") || profiles::profileFor (s.plugin).serialOnly; };
        if (t.instrument != nullptr && shares (*t.instrument))
            return true;
        for (const auto& s : t.chain)
            if (shares (*s))
                return true;
        return false;
    }

    // A fader (or a volume lane's value) in dB with a VCA offset added. -100 is silence, the fader's bottom, whatever the offset: the
    // offset must not lift a track that is switched off by its fader.
    static float faderGain (float db, float vcaDb)
    {
        return db <= -100.0f ? 0.0f : juce::Decibels::decibelsToGain (db + vcaDb, -100.0f);
    }

    // The fader and the balance of a track as the two channel gains; `vcaDb` is its group's offset (0 for none).
    static void trackGains (const Track& t, float vcaDb, float& left, float& right)
    {
        const float gain = faderGain (t.gainDb, vcaDb);
        float l = 1.0f, r = 1.0f;
        panGains (t.pan, l, r);
        left = gain * l;
        right = gain * r;
    }

    static bool parsePluginTarget (const juce::String& targetId, int& slotIndex, int& paramIndex)
    {
        if (! targetId.startsWith ("plugin:"))
            return false;
        const auto rest = targetId.substring (7);
        const int colon = rest.indexOfChar (':');
        if (colon <= 0 || colon + 1 >= rest.length())
            return false;
        const auto sStr = rest.substring (0, colon);
        const auto pStr = rest.substring (colon + 1);
        const bool isInst = (sStr == "-1");
        if ((! isInst && ! sStr.containsOnly ("0123456789")) || ! pStr.containsOnly ("0123456789"))
            return false;
        slotIndex = isInst ? -1 : sStr.getIntValue();
        paramIndex = pStr.getIntValue();
        return slotIndex >= -1 && paramIndex >= 0;
    }

    static juce::String pluginTargetId (int slot, int param)
    {
        return "plugin:" + juce::String (slot) + ":" + juce::String (param);
    }

    // A plugin was put in at `insertedSlot`: the lanes of the plugins behind it follow them one place on.
    static void remapAutomationOnInsert (Track& t, int insertedSlot)
    {
        for (auto& lane : t.automation)
        {
            if (lane.slotIndex >= insertedSlot)
            {
                ++lane.slotIndex;
                lane.targetId = pluginTargetId (lane.slotIndex, lane.paramIndex);
            }
        }
        int s = -1, p = -1;
        if (parsePluginTarget (t.activeAutoTarget, s, p) && s >= insertedSlot)
            t.activeAutoTarget = pluginTargetId (s + 1, p);
    }

    static void remapAutomationOnRemove (Track& t, int removedSlot)
    {
        t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                            [removedSlot] (const AutomationLane& l) { return l.slotIndex == removedSlot; }),
                            t.automation.end());
        for (auto& lane : t.automation)
        {
            if (lane.slotIndex > removedSlot)
            {
                --lane.slotIndex;
                lane.targetId = pluginTargetId (lane.slotIndex, lane.paramIndex);
            }
        }
        int s = -1, p = -1;
        if (parsePluginTarget (t.activeAutoTarget, s, p))
        {
            if (s == removedSlot)
                t.activeAutoTarget = "volume";
            else if (s > removedSlot)
                t.activeAutoTarget = pluginTargetId (s - 1, p);
        }
    }

    static int remapMovedSlot (int s, int from, int to)
    {
        if (from == to || s < 0) return s;
        if (s == from) return to;
        if (from < to && s > from && s <= to) return s - 1;
        if (from > to && s >= to && s < from) return s + 1;
        return s;
    }

    static void remapAutomationOnMove (Track& t, int from, int to)
    {
        if (from == to) return;
        for (auto& lane : t.automation)
        {
            if (lane.slotIndex >= 0)
            {
                const int mapped = remapMovedSlot (lane.slotIndex, from, to);
                if (mapped != lane.slotIndex)
                {
                    lane.slotIndex = mapped;
                    lane.targetId = pluginTargetId (lane.slotIndex, lane.paramIndex);
                }
            }
        }
        int s = -1, p = -1;
        if (parsePluginTarget (t.activeAutoTarget, s, p))
        {
            const int mapped = remapMovedSlot (s, from, to);
            if (mapped != s)
                t.activeAutoTarget = pluginTargetId (mapped, p);
        }
    }

    static void clearPluginAutomation (Track& t)
    {
        t.automation.erase (std::remove_if (t.automation.begin(), t.automation.end(),
                                            [] (const AutomationLane& l) { return l.slotIndex >= 0; }),
                            t.automation.end());
        int s = -1, p = -1;
        if (parsePluginTarget (t.activeAutoTarget, s, p) && s >= 0)
            t.activeAutoTarget = "volume";
    }

    // Takes the lanes of the track's instrument off it (slot -1 with a parameter; volume and pan have none). Returns how many. A lane names a
    // parameter by its number, so one left behind would turn another control of the next instrument.
    static int clearInstrumentAutomation (Track& t)
    {
        const auto first = std::remove_if (t.automation.begin(), t.automation.end(),
                                           [] (const AutomationLane& l) { return l.slotIndex == -1 && l.paramIndex >= 0; });
        const int removed = (int) (t.automation.end() - first);
        t.automation.erase (first, t.automation.end());
        int s = -1, p = -1;
        if (parsePluginTarget (t.activeAutoTarget, s, p) && s == -1)
            t.activeAutoTarget = "volume";
        return removed;
    }

    static const AutomationLane* findActiveLane (const std::vector<AutomationLane>& lanes, juce::StringRef targetId)
    {
        for (const auto& lane : lanes)
            if (lane.enabled && ! lane.overriding && ! lane.points.empty() && lane.targetId == targetId)
                return &lane;
        return nullptr;
    }

    static void mixTrackBlock (const juce::AudioBuffer<float>& src, juce::AudioBuffer<float>& out,
                               int outOffset, int count, juce::int64 blockStart,
                               float baseGainDb, float basePan,
                               const AutomationLane* volLane, const AutomationLane* panLane,
                               float vcaDb, float width, float* outPeakL = nullptr, float* outPeakR = nullptr)
    {
        const int channels = juce::jmin (2, out.getNumChannels());
        // a width of 1 is left out of the loops below, so a track that does not change its width is the same bytes as before
        const bool widened = width != 1.0f;
        float same = 1.0f, cross = 0.0f;
        widthGains (width, same, cross);
        if (volLane == nullptr && panLane == nullptr && ! widened)
        {
            const float gain = faderGain (baseGainDb, vcaDb);
            float l = 1.0f, r = 1.0f;
            panGains (basePan, l, r);
            const float left = gain * l, right = gain * r;
            for (int ch = 0; ch < channels; ++ch)
                out.addFrom (ch, outOffset, src, ch, 0, count, ch == 0 ? left : right);
            if (outPeakL != nullptr)
                *outPeakL = src.getNumChannels() > 0 ? src.getMagnitude (0, 0, count) * left : 0.0f;
            if (outPeakR != nullptr)
                *outPeakR = src.getNumChannels() > 1 ? src.getMagnitude (1, 0, count) * right : 0.0f;
            return;
        }

        const float* srcL = src.getNumChannels() > 0 ? src.getReadPointer (0) : nullptr;
        const float* srcR = src.getNumChannels() > 1 ? src.getReadPointer (1) : srcL;
        float* dstL = channels > 0 ? out.getWritePointer (0, outOffset) : nullptr;
        float* dstR = channels > 1 ? out.getWritePointer (1, outOffset) : nullptr;
        float pL = 0.0f, pR = 0.0f;
        for (int s = 0; s < count; ++s)
        {
            const juce::int64 pos = blockStart + s;
            const float gainDb = volLane != nullptr ? autoNormToDb (volLane->evaluateAt (pos)) : baseGainDb;
            const float panVal = panLane != nullptr ? juce::jlimit (-1.0f, 1.0f, panLane->evaluateAt (pos) * 2.0f - 1.0f) : basePan;
            const float gain = faderGain (gainDb, vcaDb);
            float panL = 1.0f, panR = 1.0f;
            panGains (panVal, panL, panR);
            float inL = srcL != nullptr ? srcL[s] : 0.0f;
            float inR = srcR != nullptr ? srcR[s] : 0.0f;
            if (widened)
            {
                const float l = same * inL + cross * inR;
                const float r = cross * inL + same * inR;
                inL = l;
                inR = r;
            }
            const float vL = inL * (gain * panL);
            const float vR = inR * (gain * panR);
            if (dstL != nullptr) dstL[s] += vL;
            if (dstR != nullptr) dstR[s] += vR;
            if (std::isfinite (vL)) pL = juce::jmax (pL, std::abs (vL));
            if (std::isfinite (vR)) pR = juce::jmax (pR, std::abs (vR));
        }
        if (outPeakL != nullptr) *outPeakL = pL;
        if (outPeakR != nullptr) *outPeakR = pR;
    }

    // Sets the playhead for the block that starts at `start`: the position, the tempo and the time signature, and the loop.
    void publishHead (juce::int64 start, bool playing)
    {
        const double beat = tempo.samplesToBeats ((double) start);
        head.set (start, playing, tempo.bpmAtBeat (beat), beat);
        const MeterPoint meter = tempo.meterAtBeat (beat);
        head.setTimeSignature (meter.numerator, meter.denominator);
        head.setIsLooping (loopOn);
        if (loopOn)
            head.setLoopPoints (tempo.samplesToBeats ((double) loopStart), tempo.samplesToBeats ((double) loopEnd));
    }

public:
    // The metronome: a click of 15 ms at every beat that starts in [start - click, start + n). It is computed from the distance since
    // each beat, so a block that starts in the middle of a click gets the rest of it, and nothing is kept between blocks. Public: the count-in
    // (F5) draws its clicks on a tempo map of its own, on the transport's thread.
    static void addMetronomeWith (juce::AudioBuffer<float>& out, juce::int64 start, const TempoMap& map, bool on)
    {
        if (! on)
            return;
        const int n = out.getNumSamples();
        const double sr = map.sampleRate;
        const juce::int64 click = (juce::int64) std::llround (0.015 * sr);
        if (click <= 0 || sr <= 0.0)
            return;
        const double beatsFrom = map.samplesToBeats ((double) (start - click));
        const double beatsTo = map.samplesToBeats ((double) (start + n));
        for (juce::int64 k = juce::jmax ((juce::int64) 0, (juce::int64) std::floor (beatsFrom)); (double) k <= beatsTo; ++k)
        {
            const double beatSample = map.beatsToSamples ((double) k);
            const juce::int64 onset = (juce::int64) std::llround (beatSample);
            const juce::int64 from = juce::jmax (start, onset), to = juce::jmin (start + n, onset + click);
            if (to <= from)
                continue;
            const bool bar = map.barBeatAt (beatSample).beat == 1;
            const double frequency = bar ? 1500.0 : 1000.0;
            const float amplitude = bar ? 0.35f : 0.25f;
            for (juce::int64 s = from; s < to; ++s)
            {
                const double t = (double) (s - onset);
                const float v = amplitude * (float) (std::exp (-6.0 * t / (double) click) * std::sin (2.0 * juce::MathConstants<double>::pi * frequency * t / sr));
                for (int ch = 0; ch < juce::jmin (2, out.getNumChannels()); ++ch)
                    out.addSample (ch, (int) (s - start), v);
            }
        }
    }

    void addMetronome (juce::AudioBuffer<float>& out, juce::int64 start) const
    {
        addMetronomeWith (out, start, tempo, metronomeOn);
    }

private:

    // The fallback for a block the lock missed (processBlock): it plays the clips from the snapshot, so it never monitors. An input is heard
    // only through runChain, on the locked path.
    void processBlockFromSnapshot (juce::AudioBuffer<float>& out, juce::int64 start)
    {
        int snapIdx = 0;
        for (;;)
        {
            snapIdx = activeSnapshot.load (std::memory_order_acquire);
            snapshotReaders[(size_t) snapIdx].fetch_add (1, std::memory_order_acq_rel);
            if (activeSnapshot.load (std::memory_order_acquire) == snapIdx)
                break;
            snapshotReaders[(size_t) snapIdx].fetch_sub (1, std::memory_order_release);
        }
        struct ReaderGuard
        {
            std::atomic<int>& counter;
            ~ReaderGuard() { counter.fetch_sub (1, std::memory_order_release); }
        } guard { snapshotReaders[(size_t) snapIdx] };

        auto& snap = snapshots[(size_t) snapIdx];
        const bool continuing = lastBlockWasFallback && snap.tracks.size() == lastFallbackTrackCount && snap.trackOrder == lastFallbackTrackOrder;
        lastBlockWasFallback = true;
        lastFallbackTrackCount = snap.tracks.size();
        lastFallbackTrackOrder = snap.trackOrder;
        if (! continuing)
            for (auto& fs : fallbackSynths)
                fs.reset();

        computeAudibility (snap.tracks, snap.topoOrder, snap.audibleScratch, snap.preOnlyScratch);

        const int n = out.getNumSamples();
        const int channels = juce::jmin (2, out.getNumChannels());
        for (int done = 0; done < n; done += kBlockSize)
        {
            const int count = juce::jmin (kBlockSize, n - done);
            const juce::int64 blockStart = start + done;
            for (size_t i = 0; i < snap.tracks.size(); ++i)
                if (snap.tracks[i].kind == TrackKind::Bus && i < snap.busInputs.size())
                    snap.busInputs[i].clear (0, count);

            for (int tiInt : snap.topoOrder)
            {
                if (! juce::isPositiveAndBelow (tiInt, (int) snap.tracks.size()))
                    continue;
                const size_t ti = (size_t) tiInt;
                const auto& st = snap.tracks[ti];
                const bool isBus = (st.kind == TrackKind::Bus);
                const bool isAudible = ti < snap.audibleScratch.size() && snap.audibleScratch[ti];
                const bool preOnly = ti < snap.preOnlyScratch.size() && snap.preOnlyScratch[ti];
                if (! (isAudible || preOnly) || (! isBus && ! (st.frozen && st.frozenAudio != nullptr) && st.clips.empty() && st.midiClips.empty() && ! st.isMidi))
                {
                    if (ti < fallbackSynths.size())
                        fallbackSynths[ti].reset();
                    continue;
                }
                if (isBus)
                {
                    snapshotScratch.clear (0, count);
                    if (ti < snap.busInputs.size())
                        for (int ch = 0; ch < 2; ++ch)
                            snapshotScratch.copyFrom (ch, 0, snap.busInputs[ti], ch, 0, count);
                    if (ti < fallbackSynths.size())
                        fallbackSynths[ti].reset();
                }
                else if (st.frozen && st.frozenAudio != nullptr)
                {
                    copyFrozenSlice (*st.frozenAudio, blockStart, count, snapshotScratch);
                    if (ti < fallbackSynths.size())
                        fallbackSynths[ti].reset();
                }
                else
                {
                    mixClipList (st.clips, blockStart, count, snapshotScratch, snap.layered, snap.crossfadeSamples);
                    if (st.isMidi && ! st.hasMidiPlugin && ti < fallbackSynths.size())
                    {
                        auto& synth = fallbackSynths[ti];
                        if (snap.sampleRate > 0.0 && std::abs (synth.getSampleRate() - snap.sampleRate) > 0.5)
                            synth.prepare (snap.sampleRate);
                        snapshotMidiScratch.clear();
                        collectMidiEvents (st.midiClips, snap.tempo, blockStart, count, snapshotMidiScratch, ! continuing && done == 0, &synth);
                        if (st.isMidi && st.armed)
                            appendLiveMidiSlice (liveMidiScratch, done, count, snapshotMidiScratch);
                        juce::AudioBuffer<float> view (snapshotScratch.getArrayOfWritePointers(), 2, count);
                        synth.process (view, snapshotMidiScratch);
                    }
                    else if (ti < fallbackSynths.size())
                    {
                        fallbackSynths[ti].reset();
                    }
                }
                // Polarity at the source, as runChain puts it; a frozen track's audio already has it (its freeze ran runChain).
                if (st.polarity && ! (st.frozen && st.frozenAudio != nullptr))
                    for (int ch = 0; ch < juce::jmin (2, snapshotScratch.getNumChannels()); ++ch)
                        juce::FloatVectorOperations::negate (snapshotScratch.getWritePointer (ch, 0), snapshotScratch.getReadPointer (ch, 0), count);
                for (const auto& snd : st.sends)
                {
                    if (! snd.preFader || snd.mute) continue;
                    if (juce::isPositiveAndBelow (snd.targetTrack, (int) snap.tracks.size())
                        && snap.tracks[(size_t) snd.targetTrack].kind == TrackKind::Bus
                        && (size_t) snd.targetTrack < snap.busInputs.size())
                    {
                        const float sg = juce::Decibels::decibelsToGain (snd.levelDb, -100.0f);
                        for (int ch = 0; ch < 2; ++ch)
                            snap.busInputs[(size_t) snd.targetTrack].addFrom (ch, 0, snapshotScratch, ch, 0, count, sg);
                    }
                }
                if (preOnly)
                    continue;   // muted: nothing after the fader
                if (ti < snap.postScratches.size())
                {
                    snap.postScratches[ti].clear (0, count);
                    mixTrackBlock (snapshotScratch, snap.postScratches[ti], 0, count, blockStart, st.gainDb, st.pan,
                                   findActiveLane (st.automation, "volume"), findActiveLane (st.automation, "pan"), st.vcaDb, st.width);
                    for (const auto& snd : st.sends)
                    {
                        if (snd.preFader || snd.mute) continue;
                        if (juce::isPositiveAndBelow (snd.targetTrack, (int) snap.tracks.size())
                            && snap.tracks[(size_t) snd.targetTrack].kind == TrackKind::Bus
                            && (size_t) snd.targetTrack < snap.busInputs.size())
                        {
                            const float sg = juce::Decibels::decibelsToGain (snd.levelDb, -100.0f);
                            for (int ch = 0; ch < 2; ++ch)
                                snap.busInputs[(size_t) snd.targetTrack].addFrom (ch, 0, snap.postScratches[ti], ch, 0, count, sg);
                        }
                    }
                    if (juce::isPositiveAndBelow (st.outputTrack, (int) snap.tracks.size())
                        && snap.tracks[(size_t) st.outputTrack].kind == TrackKind::Bus
                        && (size_t) st.outputTrack < snap.busInputs.size())
                    {
                        for (int ch = 0; ch < 2; ++ch)
                            snap.busInputs[(size_t) st.outputTrack].addFrom (ch, 0, snap.postScratches[ti], ch, 0, count, 1.0f);
                    }
                    else
                    {
                        for (int ch = 0; ch < channels; ++ch)
                            out.addFrom (ch, done, snap.postScratches[ti], ch, 0, count, 1.0f);
                    }
                }
                else
                {
                    mixTrackBlock (snapshotScratch, out, done, count, blockStart, st.gainDb, st.pan,
                                   findActiveLane (st.automation, "volume"), findActiveLane (st.automation, "pan"), st.vcaDb, st.width);
                }
            }
        }
        addMetronomeWith (out, start, snap.tempo, snap.metronomeOn);
        out.applyGain (juce::Decibels::decibelsToGain (snap.masterDb, -100.0f));
        if (channels > 0)
        {
            const float mL = out.getMagnitude (0, 0, n);
            if (std::isfinite (mL)) masterPeakL = juce::jmax (masterPeakL.load(), mL);
        }
        if (channels > 1)
        {
            const float mR = out.getMagnitude (1, 0, n);
            if (std::isfinite (mR)) masterPeakR = juce::jmax (masterPeakR.load(), mR);
        }
    }

    // Processes one chain slot in place, blending dry and wet when wet < 0.9999f. Real-time safe (uses pre-allocated dryScratch).
    static void processSlot (Slot& s, juce::AudioBuffer<float>& buf, juce::MidiBuffer& midi)
    {
        if (s.bypass || s.instance == nullptr)
            return;
        const float w = juce::jlimit (0.0f, 1.0f, s.wet);
        if (w >= 0.9999f)
        {
            s.instance->processBlock (buf, midi);
            return;
        }
        const int n = buf.getNumSamples();
        const int dryCh = juce::jmin (2, buf.getNumChannels(), s.dryScratch.getNumChannels());
        if (n <= 0 || dryCh <= 0 || s.dryScratch.getNumSamples() < n)
        {
            s.instance->processBlock (buf, midi);
            return;
        }
        for (int ch = 0; ch < dryCh; ++ch)
            s.dryScratch.copyFrom (ch, 0, buf, ch, 0, n);
        s.instance->processBlock (buf, midi);
        const float dryGain = 1.0f - w;
        for (int ch = 0; ch < dryCh; ++ch)
        {
            const float* dry = s.dryScratch.getReadPointer (ch);
            float* dst = buf.getWritePointer (ch);
            for (int i = 0; i < n; ++i)
                dst[i] = dry[i] * dryGain + dst[i] * w;
        }
    }

    // Copies [start, start + n) of `frozenAudio` into `dest` (cleared first, clamped to buffer length). Audio-thread safe.
    static void copyFrozenSlice (const juce::AudioBuffer<float>& frozenAudio, juce::int64 start, int n, juce::AudioBuffer<float>& dest)
    {
        const int clearN = juce::jmin (n, dest.getNumSamples());
        if (clearN <= 0)
            return;
        dest.clear (0, clearN);
        const int audioLen = frozenAudio.getNumSamples();
        const int dstCh = dest.getNumChannels();
        const int srcCh = frozenAudio.getNumChannels();
        if (audioLen <= 0 || dstCh <= 0 || srcCh <= 0 || start >= (juce::int64) audioLen || start + clearN <= 0)
            return;
        const juce::int64 srcStart = juce::jmax ((juce::int64) 0, start);
        const juce::int64 srcEnd = juce::jmin ((juce::int64) audioLen, start + clearN);
        const int count = (int) (srcEnd - srcStart);
        const int dstOffset = (int) (srcStart - start);
        if (count <= 0)
            return;
        const int chs = juce::jmin (2, dstCh, srcCh);
        for (int ch = 0; ch < chs; ++ch)
            dest.copyFrom (ch, dstOffset, frozenAudio, ch, (int) srcStart, count);
        if (chs == 1 && dstCh >= 2)
            dest.copyFrom (1, dstOffset, dest, 0, dstOffset, count);
    }

    // The block [start, start + n) of the track through its clips and its pre-fader slots, left in track.scratch. Silent outside the audio.
    // Whether `t` plays its device input now instead of its clips (F6). In Auto that is while a take records and while the transport is stopped
    // (`rolling` false, the stopped pass). Never in a render, never for a frozen track, a bus, a MIDI track or a track with no input.
    bool monitoringInput (const Track& t, bool rolling) const
    {
        if (rendering() || t.frozen || ! t.armed || t.isBus() || t.isMidi || t.inputLeft < 0 || t.monitor == MonitorMode::Off)
            return false;
        if (t.monitor == MonitorMode::In)
            return true;
        return recording.load() || ! rolling;
    }

    // Copies a monitoring track's device inputs into its scratch: channel 0 from inputLeft, channel 1 from inputRight (inputLeft again for a mono
    // input). Sample i of this call is device sample liveInputOffset + liveOffset + i. An input that is off, or a sample past the device block,
    // is silence. No allocation.
    void copyMonitoredInputs (Track& t, int n, int liveOffset)
    {
        const int base = liveInputOffset + liveOffset;
        const int first = juce::jmax (0, -base);
        const int last = juce::jmin (n, liveInputSamples - base);
        for (int ch = 0; ch < juce::jmin (2, t.scratch.getNumChannels()); ++ch)
        {
            const int input = (ch == 1 && t.inputRight >= 0) ? t.inputRight : t.inputLeft;
            const float* src = (liveInputs != nullptr && juce::isPositiveAndBelow (input, liveInputCount)) ? liveInputs[input] : nullptr;
            t.scratch.clear (ch, 0, n);
            if (src != nullptr && last > first)
                juce::FloatVectorOperations::copy (t.scratch.getWritePointer (ch, first), src + base + first, last - first);
        }
    }

    void runChain (Track& t, juce::int64 start, int n, const juce::MidiBuffer* liveMidi = nullptr, int liveOffset = 0,
                   bool resumeSpanning = false)
    {
        if (n <= 0)
            return;
        const bool rolling = rollingPass.load (std::memory_order_relaxed);
        const bool monitors = monitoringInput (t, rolling);
        if (t.frozen && t.frozenAudio != nullptr)
        {
            copyFrozenSlice (*t.frozenAudio, start, n, t.scratch);
        }
        else
        {
            t.midi.clear();
            if (t.isBus())
            {
                t.scratch.clear (0, n);
                for (int ch = 0; ch < 2; ++ch)
                    t.scratch.copyFrom (ch, 0, t.busInput, ch, 0, n);
            }
            else
            {
                // a monitoring track plays its device input in place of its clips (the same chain, fader and pan follow)
                if (monitors)
                    copyMonitoredInputs (t, n, liveOffset);
                else if (rolling)
                    mixClips (t, start, n, t.scratch, layered, crossfadeSamples);
                else
                    t.scratch.clear (0, n);   // the stopped pass plays no clips: an armed MIDI track sounds its live input only
                if (! rendering() && t.pendingNoteFlush)
                {
                    t.activeNotes.appendNoteOffs (t.midi, 0);
                    t.activeNotes.reset();
                    t.pendingNoteFlush = false;
                }
                ActiveNoteMask resumed;   // notes another clip holds too: they go on
                if (! rendering() && (t.releasedChannels != 0 || t.releasedNotes.any()))
                {
                    for (size_t w = 0; w < resumed.words.size(); ++w)
                    {
                        resumed.words[w] = t.releasedNotes.words[w] & t.activeNotes.words[w] & ~t.live.notes.words[w];
                        t.activeNotes.words[w] &= ~resumed.words[w];
                    }
                    resumed.appendNoteOffs (t.midi, 0);
                    restateControllers (t.midiClips, tempo, start, t.releasedChannels, t.live, t.midi);
                    t.releasedNotes.reset();
                    t.releasedChannels = 0;
                }
                if (rolling)   // the stopped pass plays no clip MIDI (its clips are not played either)
                    collectMidiEvents (t.midiClips, tempo, start, n, t.midi, resumeSpanning, nullptr, &resumed);
                if (liveMidi != nullptr)
                    appendLiveMidiSlice (*liveMidi, liveOffset, n, t.midi);
                if (! rendering())
                {
                    t.activeNotes.updateFromBuffer (t.midi);
                    if (liveMidi != nullptr)
                        t.live.update (*liveMidi, liveOffset, n);
                    t.live.keepOnly (t.activeNotes);
                }
                if (t.instrument != nullptr && t.instrument->instance != nullptr && ! t.instrument->bypass)
                {
                    for (const auto& lane : t.automation)
                    {
                        if (! lane.enabled || lane.overriding || lane.points.empty() || lane.slotIndex != -1 || lane.paramIndex < 0)
                            continue;
                        const auto& params = t.instrument->instance->getParameters();
                        if (juce::isPositiveAndBelow (lane.paramIndex, params.size()) && params[lane.paramIndex] != nullptr)
                            params[lane.paramIndex]->setValue (lane.evaluateAt (start));
                    }
                    if (t.scratch.getNumChannels() >= 4)
                    {
                        t.scratch.clear (2, 0, n);
                        t.scratch.clear (3, 0, n);
                    }
                    juce::AudioBuffer<float> instView (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), n);
                    processSlot (*t.instrument, instView, t.midi);
                }
                else
                {
                    bool pluginAcceptsMidi = false;
                    for (auto& s : t.chain)
                    {
                        if (s->instance != nullptr && ! s->bypass && s->instance->acceptsMidi())
                        {
                            pluginAcceptsMidi = true;
                            break;
                        }
                    }
                    if (t.isMidi && t.synth != nullptr && ! pluginAcceptsMidi)
                    {
                        juce::AudioBuffer<float> synthView (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), n);
                        t.synth->process (synthView, t.midi);
                    }
                }
            }
            juce::AudioBuffer<float> view (t.scratch.getArrayOfWritePointers(), t.scratch.getNumChannels(), n);
            for (const auto& lane : t.automation)
            {
                if (! lane.enabled || lane.overriding || lane.points.empty() || lane.slotIndex < 0 || lane.paramIndex < 0)
                    continue;
                if (lane.slotIndex < (int) t.chain.size())
                {
                    auto* inst = t.chain[(size_t) lane.slotIndex]->instance.get();
                    if (inst != nullptr)
                    {
                        const auto& params = inst->getParameters();
                        if (juce::isPositiveAndBelow (lane.paramIndex, params.size()) && params[lane.paramIndex] != nullptr)
                            params[lane.paramIndex]->setValue (lane.evaluateAt (start));
                    }
                }
            }
            // Polarity is at the source, before the chain (a frozen track has it baked in: its freeze ran this). A sign flip, no allocation.
            if (t.polarity)
                for (int ch = 0; ch < juce::jmin (2, t.scratch.getNumChannels()); ++ch)
                    juce::FloatVectorOperations::negate (t.scratch.getWritePointer (ch, 0), t.scratch.getReadPointer (ch, 0), n);
            for (auto& s : t.chain)
            {
                if (s->postFader)
                    continue;   // runPostFader, after the fader
                feedSidechain (*s, t.scratch, n);
                processSlot (*s, view, t.midi);
            }
        }
    }

    // Fills channels 2 and 3 of a track's chain buffer (scratch, or postScratch after the fader) for the slot's sidechain input: the source
    // track's output, or silence. Audio thread.
    void feedSidechain (const Slot& s, juce::AudioBuffer<float>& buf, int n) const
    {
        if (buf.getNumChannels() < 4)
            return;
        const int sc = s.sidechainTrack;
        if (s.instance != nullptr && s.instance->getTotalNumInputChannels() >= 4 && juce::isPositiveAndBelow (sc, (int) tracks.size()))
        {
            const auto& scBuf = tracks[(size_t) sc]->postScratch;
            const int scCh = juce::jmin (2, scBuf.getNumChannels());
            for (int ch = 0; ch < scCh; ++ch)
                buf.copyFrom (2 + ch, 0, scBuf, ch, 0, n);
            for (int ch = scCh; ch < 2; ++ch)
                buf.clear (2 + ch, 0, n);
        }
        else
        {
            buf.clear (2, 0, n);
            buf.clear (3, 0, n);
        }
    }

    // The post-fader slots of a track, in chain order, on the fader's output in postScratch, after runChain (which has set their automation
    // and left the block's MIDI in t.midi). A frozen track's audio is all it plays: freeze refuses a post-fader slot. Audio thread, no allocation.
    void runPostFader (Track& t, int n)
    {
        if (n <= 0 || (t.frozen && t.frozenAudio != nullptr))
            return;
        for (int ch = 2; ch < t.postScratch.getNumChannels(); ++ch)
            t.postScratch.clear (ch, 0, n);
        juce::AudioBuffer<float> view (t.postScratch.getArrayOfWritePointers(), t.postScratch.getNumChannels(), n);
        for (auto& s : t.chain)
        {
            if (! s->postFader)
                continue;
            feedSidechain (*s, t.postScratch, n);
            processSlot (*s, view, t.midi);
        }
    }

    bool rendering() const { return offline; }
    bool offline = false;
    struct OfflineScope
    {
        explicit OfflineScope (Session& s) : session (s), ownsScope (! s.offline)
        {
            if (ownsScope) { session.offline = true; session.prepareLocked (true); }
        }
        ~OfflineScope()
        {
            if (ownsScope) { session.offline = false; session.prepareLocked (false); }
        }
        Session& session;
        bool ownsScope = false;
    };

    std::unique_ptr<juce::AudioFormatWriter> makeWriter (const juce::File& file, int bits, juce::String& error)
    {
        file.deleteFile();
        std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
        if (stream == nullptr) { error = "Cannot write " + file.getFullPathName(); return nullptr; }
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (sampleRate).withNumChannels (2).withBitsPerSample (bits == 16 || bits == 24 ? bits : 32));
        if (writer == nullptr) error = "Cannot create a WAV writer for " + file.getFileName();
        return writer;
    }
};
}
