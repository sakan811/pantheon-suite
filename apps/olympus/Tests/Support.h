// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

#pragma once

#include "AutoWrite.h"
#include "Analyze.h"
#include "Advice.h"
#include "Check.h"
#include "PumpedTask.h"
#include "Edit.h"
#include "Mcp.h"
#include "Record.h"
#include "Settings.h"
#include "StretchTests.h"
#include "TempoTests.h"
#include "TestPlugin.h"
#include "../Source/Transport.h"
#include "ProtocolOutTests.h"
#include <array>
#include <atomic>
#include <cstdlib>
#include <new>
#include <cstring>
#include <chrono>
#include <limits>
#include <stdexcept>
#include <sstream>
#include <thread>

// What the checks of the session share: files of known audio, calls to the server, and stand-ins for a busy lock or plugin.
using namespace olympus;

namespace test
{
inline void check (bool ok, const char* what) { check (ok, std::string (what)); }
inline void check (bool ok, const juce::String& what) { check (ok, what.toStdString()); }
}

inline juce::File tempFolder()
{
    static auto folder = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("olympus-tests-" + juce::String (juce::Time::currentTimeMillis())
                                                                                                           + "-" + juce::Uuid().toString().substring (0, 8)); // two runs may start in the same millisecond
    folder.createDirectory();
    return folder;
}

// A WAV of `channels` channels at `rate`: a sine (amplitude `level`, `freq`), or, with freq 0, one impulse of 0.5 at sample `impulseAt`.
// `bits` 32 writes float, which holds samples past the 24-bit range (the gain-overflow checks).
inline juce::File makeWav (const juce::String& name, double rate, int channels, int length, float level, double freq, int impulseAt = 100, int bits = 24)
{
    juce::AudioBuffer<float> b (channels, length);
    b.clear();
    for (int ch = 0; ch < channels; ++ch)
        for (int i = 0; i < length; ++i)
            b.setSample (ch, i, freq > 0.0 ? level * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / rate) : (i == impulseAt ? level : 0.0f));
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (rate).withNumChannels (channels).withBitsPerSample (bits));
    writer->writeFromAudioSampleBuffer (b, 0, length);
    return file;
}

inline juce::AudioBuffer<float> readWav (const juce::File& file, double* rate = nullptr)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (file));
    juce::AudioBuffer<float> b (r != nullptr ? (int) r->numChannels : 1, r != nullptr ? (int) r->lengthInSamples : 0);
    if (r != nullptr) { r->read (&b, 0, b.getNumSamples(), 0, true, true); if (rate != nullptr) *rate = r->sampleRate; }
    return b;
}

inline int peakIndex (const juce::AudioBuffer<float>& b, int ch = 0)
{
    int at = -1;
    float best = 0.0f;
    for (int i = 0; i < b.getNumSamples(); ++i)
        if (std::abs (b.getSample (ch, i)) > best) { best = std::abs (b.getSample (ch, i)); at = i; }
    return at;
}

inline void setGain (Session& s, int track, int slot, double db)
{
    auto* inst = s.tracks[(size_t) track]->chain[(size_t) slot]->instance.get();
    auto* p = dynamic_cast<juce::RangedAudioParameter*> (inst->getParameters()[0]);
    p->setValue (p->convertTo0to1 ((float) db));
}

inline double gainOf (Session& s, int track, int slot)
{
    auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.tracks[(size_t) track]->chain[(size_t) slot]->instance->getParameters()[0]);
    return (double) p->convertFrom0to1 (p->getValue());
}

// A plugin as a scan would describe it (a hand-built description, so no plugin is needed).
inline juce::PluginDescription described (const juce::String& name, const juce::String& maker, const juce::String& format, const juce::String& file)
{
    juce::PluginDescription d;
    d.name = name;
    d.manufacturerName = maker;
    d.pluginFormatName = format;
    d.fileOrIdentifier = file;
    d.category = "Effect";
    d.version = "1.0";
    d.uniqueId = name.hashCode() ^ maker.hashCode();
    d.numInputChannels = d.numOutputChannels = 2;
    return d;
}

// A tools/call of `server`, as a client makes it: the result (content and isError).
inline juce::var toolCall (McpServer& server, const juce::String& tool, const juce::String& argsJson)
{
    static int id = 1000;
    juce::var req;
    juce::JSON::parse ("{\"jsonrpc\":\"2.0\",\"id\":" + juce::String (++id) + ",\"method\":\"tools/call\",\"params\":{\"name\":\"" + tool + "\",\"arguments\":" + argsJson + "}}", req);
    return server.handle (req)["result"];
}

inline juce::String toolText (const juce::var& result) { return result["content"][0]["text"].toString(); }

inline juce::var toolJson (const juce::var& result) { juce::var v; juce::JSON::parse (toolText (result), v); return v; }

inline bool close (double a, double b) { return std::abs (a - b) < 1e-4; }

// Two channels of `length` samples of `value`: the audio of a clip made in code.
inline std::shared_ptr<juce::AudioBuffer<float>> constantAudio (int length, float value)
{
    auto b = std::make_shared<juce::AudioBuffer<float>> (2, length);
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (b->getWritePointer (ch), value, length);
    return b;
}

inline juce::AudioBuffer<float> mixOf (Session& s, int track, juce::int64 from, int n)
{
    juce::AudioBuffer<float> b (2, n);
    Session::mixClips (*s.tracks[(size_t) track], from, n, b, false, 0);
    return b;
}

// The samples [from, to) of both channels are equal in a and b.
inline bool sameSamples (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int from, int to)
{
    for (int ch = 0; ch < 2; ++ch)
        for (int i = from; i < to; ++i)
            if (std::abs (a.getSample (ch, i) - b.getSample (ch, i)) > 0.0f)
                return false;
    return true;
}

inline void setMonitorGain (Session& s, int slot, double db)
{
    auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.monitor[(size_t) slot]->instance->getParameters()[0]);
    p->setValue (p->convertTo0to1 ((float) db));
}

inline double monitorGainOf (Session& s, int slot)
{
    auto* p = dynamic_cast<juce::RangedAudioParameter*> (s.monitor[(size_t) slot]->instance->getParameters()[0]);
    return (double) p->convertFrom0to1 (p->getValue());
}

// Two buffers hold the same samples, exactly.
inline bool sameAudio (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b)
{
    if (a.getNumChannels() != b.getNumChannels() || a.getNumSamples() != b.getNumSamples())
        return false;
    for (int ch = 0; ch < a.getNumChannels(); ++ch)
        for (int i = 0; i < a.getNumSamples(); ++i)
            if (a.getSample (ch, i) != b.getSample (ch, i))
                return false;
    return true;
}

// Every sample of `out` is `in` times `gain` (to 1e-5).
inline bool scaledBy (const juce::AudioBuffer<float>& out, const juce::AudioBuffer<float>& in, float gain)
{
    for (int ch = 0; ch < out.getNumChannels(); ++ch)
        for (int i = 0; i < out.getNumSamples(); ++i)
            if (std::abs (out.getSample (ch, i) - in.getSample (ch, i) * gain) > 1e-5f)
                return false;
    return true;
}

inline void fillSine (juce::AudioBuffer<float>& b, double freq, float level, double rate)
{
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
        for (int i = 0; i < b.getNumSamples(); ++i)
            b.setSample (ch, i, level * (float) std::sin (2.0 * juce::MathConstants<double>::pi * freq * i / rate));
}

// The largest difference between channel `ch` of `b` and `x`; a length that differs counts as a large error.
inline double maxError (const juce::AudioBuffer<float>& b, int ch, const std::vector<float>& x)
{
    if (b.getNumSamples() != (int) x.size())
        return 1e9;
    double worst = 0.0;
    for (int i = 0; i < b.getNumSamples(); ++i)
        worst = juce::jmax (worst, std::abs ((double) b.getSample (ch, i) - (double) x[(size_t) i]));
    return worst;
}

inline bool isFloatFile (const juce::File& file)
{
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> r (fm.createReaderFor (file));
    return r != nullptr && r->usesFloatingPointData;
}

// Pushes `in` into the recorder in blocks of 100, 512, 37 and 1100 frames: the last is longer than the recorder's block, so it is cut.
inline void feedRecorder (Recorder& rec, const std::vector<std::vector<float>>& in, int frames)
{
    const int sizes[] = { 100, 512, 37, 1100 };
    int pos = 0, k = 0;
    while (pos < frames)
    {
        const int n = juce::jmin (sizes[k++ % 4], frames - pos);
        const float* ptrs[2] = { in[0].data() + pos, in[1].data() + pos };
        rec.push (ptrs, 2, n);
        pos += n;
    }
}

struct SpyState
{
    std::atomic<int> inProcess { 0 };
    std::atomic<int> inState { 0 };
    std::atomic<int> raceDetected { 0 };
    std::atomic<int> processCalls { 0 };
    std::atomic<int> stateCalls { 0 };
    std::atomic<bool> blockInProcess { false };
    std::atomic<bool> enteredProcess { false };
};

class SpyPlugin : public test::GainPlugin
{
public:
    SpyPlugin (const juce::String& pluginName, std::shared_ptr<SpyState> s)
        : test::GainPlugin (pluginName, 0), state (std::move (s)) {}

    void processBlock (juce::AudioBuffer<float>& b, juce::MidiBuffer& m) override
    {
        state->inProcess.fetch_add (1);
        if (state->inState.load() != 0)
            state->raceDetected.fetch_add (1);
        state->processCalls.fetch_add (1);
        if (state->blockInProcess.load())
        {
            state->enteredProcess.store (true);
            for (int ms = 0; ms < 2000 && state->blockInProcess.load(); ++ms)
                std::this_thread::sleep_for (std::chrono::milliseconds (1));
        }
        test::GainPlugin::processBlock (b, m);
        state->inProcess.fetch_sub (1);
    }
    using test::GainPlugin::processBlock;

    void getStateInformation (juce::MemoryBlock& m) override
    {
        state->inState.fetch_add (1);
        if (state->inProcess.load() != 0)
            state->raceDetected.fetch_add (1);
        state->stateCalls.fetch_add (1);
        std::this_thread::yield();
        test::GainPlugin::getStateInformation (m);
        state->inState.fetch_sub (1);
    }

private:
    std::shared_ptr<SpyState> state;
};

inline juce::File writeRawWav (const juce::String& name, juce::uint32 sampleRate, juce::uint32 claimedDataBytes, juce::int64 actualPayloadBytes = -1)
{
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::FileOutputStream out (file);
    out.write ("RIFF", 4);
    out.writeInt ((int) (36 + claimedDataBytes));
    out.write ("WAVE", 4);
    out.write ("fmt ", 4);
    out.writeInt (16);
    out.writeShort (1); // PCM
    out.writeShort (2); // channels
    out.writeInt ((int) sampleRate);
    out.writeInt ((int) (sampleRate * 4));
    out.writeShort (4); // block align
    out.writeShort (16); // bits per sample
    out.write ("data", 4);
    out.writeInt ((int) claimedDataBytes);
    const juce::int64 toWrite = actualPayloadBytes < 0 ? (juce::int64) claimedDataBytes : actualPayloadBytes;
    for (juce::int64 i = 0; i < toWrite; ++i)
        out.writeByte (0);
    out.flush();
    return file;
}

inline juce::File writeTruncatedAiff (const juce::String& name, juce::uint32 claimedSamples)
{
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::FileOutputStream out (file);
    const juce::uint32 claimedAudioBytes = claimedSamples * 4;
    out.write ("FORM", 4);
    out.writeIntBigEndian ((int) (46 + claimedAudioBytes));
    out.write ("AIFF", 4);
    out.write ("COMM", 4);
    out.writeIntBigEndian (18);
    out.writeShortBigEndian (2); // channels
    out.writeIntBigEndian ((int) claimedSamples);
    out.writeShortBigEndian (16); // bits per sample
    // 80-bit IEEE 754 extended for 48000 Hz: 0x400E, 0xBB80000000000000
    const unsigned char sr48k[10] = { 0x40, 0x0e, 0xbb, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
    out.write (sr48k, 10);
    out.write ("SSND", 4);
    out.writeIntBigEndian ((int) (claimedAudioBytes + 8));
    out.writeIntBigEndian (0); // offset
    out.writeIntBigEndian (0); // blockSize
    out.flush();
    return file;
}

// Holds the session's lock for a while, as the audio callback or a render does, and says when it has taken it. A server call
// that comes back only after this let go is a call that waited for the session's lock (one Session, three users). A probe
// inside a test plugin cannot show it: juce::CriticalSection is recursive, so its own thread always gets tryEnter.
class LockHolder : public juce::Thread
{
public:
    explicit LockHolder (juce::CriticalSection& l) : Thread ("olympus lock holder"), lock (l) {}

    void run() override
    {
        lock.enter();
        holding.store (true);
        juce::Thread::sleep (kHoldMs);
        lock.exit();
    }

    // Waits until the lock is actually held here, so the call the test makes next cannot start before the hold began.
    bool waitUntilHeld()
    {
        for (int i = 0; i < 200 && ! holding.load(); ++i)
            juce::Thread::sleep (10);
        return holding.load();
    }

    static constexpr int kHoldMs = 600; // generous: the wait/answer boundaries below are ratios of it, so a loaded CI machine still separates them

private:
    juce::CriticalSection& lock;
    std::atomic<bool> holding { false };
};

// A WAV header claiming 30000 channels of 16-bit with 120000 bytes of data declared and one byte written. JUCE computes the
// bytes per frame from the channels and the depth, so the reader opens with 2 samples and 30000 channels of them.
inline juce::File writeHugeChannelWav (const juce::String& name)
{
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::FileOutputStream out (file);
    out.write ("RIFF", 4);
    out.writeInt (36 + 120000);
    out.write ("WAVE", 4);
    out.write ("fmt ", 4);
    out.writeInt (16);
    out.writeShort (1);        // PCM
    out.writeShort (30000);    // channels
    out.writeInt (8000);
    out.writeInt (8000 * 60000); // byte rate
    out.writeShort (4);        // block align (the reader computes it; 30000 channels would not fit in its 16 bits)
    out.writeShort (16);       // bits per sample
    out.write ("data", 4);
    out.writeInt (120000);
    out.writeByte (0);         // one byte of payload, so the file is more than its header
    out.flush();
    return file;
}

// The largest sample of the first `blocks` blocks processBlock makes (the snapshot path when the lock is held by another thread).
inline float playbackPeak (Session& s, int blocks = 8)
{
    float peak = 0.0f;
    for (int b = 0; b < blocks; ++b)
    {
        juce::AudioBuffer<float> out (2, 512);
        s.processBlock (out, (juce::int64) b * 512);
        peak = juce::jmax (peak, out.getMagnitude (0, 0, 512), out.getMagnitude (1, 0, 512));
    }
    return peak;
}

// Runs `fn` while another thread holds the session's lock, so the playback path must read its PlaybackSnapshot.
template <typename Fn>
void whileLockHeld (Session& s, Fn fn)
{
    std::atomic<bool> held { false }, release { false };
    std::thread holder ([&s, &held, &release]
    {
        const juce::ScopedLock sl (s.lock);
        held = true;
        while (! release.load())
            std::this_thread::sleep_for (std::chrono::milliseconds (1));
    });
    while (! held.load())
        std::this_thread::sleep_for (std::chrono::milliseconds (1));
    fn();
    release = true;
    holder.join();
}

// A WAV of two channels at 48 kHz with a constant `value` on both: a clip's audio in the tests that go through the Editor.
inline juce::File layerWav (const juce::String& name, int length, float value)
{
    juce::AudioBuffer<float> buf (2, length);
    for (int ch = 0; ch < 2; ++ch)
        juce::FloatVectorOperations::fill (buf.getWritePointer (ch), value, length);
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    std::unique_ptr<juce::OutputStream> os (file.createOutputStream());
    juce::WavAudioFormat wav;
    auto writer = wav.createWriterFor (os, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
    writer->writeFromAudioSampleBuffer (buf, 0, length);
    return file;
}

// Stereo audio with `left` on channel 0 and `right` on channel 1: with one clip on each side, the two channels show the lower clip's cover
// and the upper clip's edge separately, so the power sum can be read off them.
inline std::shared_ptr<const juce::AudioBuffer<float>> layerSplit (int length, float left, float right)
{
    auto b = std::make_shared<juce::AudioBuffer<float>> (2, length);
    juce::FloatVectorOperations::fill (b->getWritePointer (0), left, length);
    juce::FloatVectorOperations::fill (b->getWritePointer (1), right, length);
    return b;
}

inline Clip layerClip (std::shared_ptr<const juce::AudioBuffer<float>> audio, juce::int64 start, juce::int64 length, int layer,
                juce::int64 fadeIn = 0, juce::int64 fadeOut = 0)
{
    Clip c;
    c.audio = std::move (audio);
    c.start = start;
    c.length = length;
    c.layer = layer;
    c.fadeIn = fadeIn;
    c.fadeOut = fadeOut;
    return c;
}

// The mix of `clips` over [0, n), as the session's paths make it.
inline juce::AudioBuffer<float> layerMix (const std::vector<Clip>& clips, int n, bool layered, int crossfade)
{
    juce::AudioBuffer<float> out (2, n);
    Session::mixClipList (clips, 0, n, out, layered, crossfade);
    return out;
}

// The largest difference between two buffers over `n` samples, both channels.
inline float layerDiff (const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, int from, int n)
{
    float worst = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = from; i < from + n; ++i)
            worst = juce::jmax (worst, std::abs (a.getSample (ch, i) - b.getSample (ch, i)));
    return worst;
}

struct PlayedMidi
{
    juce::int64 at = 0;
    std::uint8_t status = 0, d1 = 0, d2 = 0;
};

// Feeds the input FIFO the way the device does: each event is pushed just before the 512-sample block that holds it, with its offset in that
// block (no time, so the offset is used as it is), and the blocks run from 0 until `total` samples have played.
inline void playInputBlocks (Session& s, const std::vector<PlayedMidi>& played, juce::int64 total)
{
    juce::AudioBuffer<float> out (2, 512);
    for (juce::int64 blockStart = 0; blockStart < total; blockStart += 512)
    {
        for (const auto& p : played)
            if (p.at >= blockStart && p.at < blockStart + 512)
                s.inputMidiFifo.push (MidiFifo::MidiEvent { p.status, p.d1, p.d2, (int) (p.at - blockStart), 0.0 });
        s.processBlock (out, blockStart);
    }
}

// A channel-1 note event or a sustain (CC 64) event of a take, at a timeline sample (the events of a recorded take)
inline MidiRecorder::Event ev7 (juce::int64 at, int status, int d1, int d2)
{
    MidiRecorder::Event e;
    e.position = at;
    e.bytes[0] = (std::uint8_t) status;
    e.bytes[1] = (std::uint8_t) d1;
    e.bytes[2] = (std::uint8_t) d2;
    e.size = 3;
    return e;
}

inline MidiRecorder::Event ev7c (juce::int64 at, int controller, int value)
{
    return ev7 (at, 0xB0, controller, value);
}

// A ramp file: sample i of both channels is i / 1e6, as 32-bit float (each pass of a loop take can be told apart by its value)
inline juce::File makeRamp76 (const juce::String& name, int length)
{
    juce::AudioBuffer<float> b (2, length);
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < length; ++i)
            b.setSample (ch, i, (float) i / 1.0e6f);
    auto file = tempFolder().getChildFile (name);
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (48000.0).withNumChannels (2).withBitsPerSample (32));
    writer->writeFromAudioSampleBuffer (b, 0, length);
    return file;
}

// The left channel of the clips mixed at one sample (layered, as the session plays them)
inline float valueOf76 (const std::vector<Clip>& clips, juce::int64 at, int crossfade)
{
    juce::AudioBuffer<float> out (2, 1);
    out.clear();
    Session::mixClipList (clips, at, 1, out, true, crossfade);
    return out.getSample (0, 0);
}

inline MidiRecorder::Event midiEvent76 (juce::int64 at, std::uint8_t status, std::uint8_t d1, std::uint8_t d2)
{
    MidiRecorder::Event e;
    e.position = at;
    e.bytes[0] = status;
    e.bytes[1] = d1;
    e.bytes[2] = d2;
    e.size = 3;
    return e;
}

// The routes of [81] and [82]: 0 a latent track (Test Late, 100 samples) to Master and a track's post-fader send to a bus; 1 the same send
// pre-fader; 2 the bus has the latent plugin; 3 a bus into a bus (the first has Test Delay, 64 samples) and a send into the second.
inline void buildRouteSession (Session& s, int scenario, const juce::String& tag)
{
    s.catalog.addInternal (test::GainPlugin::description ("Test Late"), [] (double, int) { return std::make_unique<test::GainPlugin> ("Test Late", 100); });
    test::addTestPlugins (s.catalog);
    juce::String err;
    const auto sine = makeWav (tag + "-sine.wav", 48000.0, 2, 9600, 0.5f, 1000.0);
    const auto low = makeWav (tag + "-low.wav", 48000.0, 2, 9600, 0.5f, 300.0);
    if (scenario == 0 || scenario == 1)
    {
        test::check (s.addTrack (sine, "Latent", err) && s.addPlugin (0, "test late", -1, err), "a latent track (100 samples) on the Master");
        test::check (s.addTrack (low, "Dry", err) && s.tracks[1]->gainDb == 0.0f, "a dry track");
        s.tracks[1]->gainDb = -3.0f;
        const int bus = s.addBusTrack ("Bus", err);
        test::check (bus == 2 && s.setTrackSend (1, bus, -6.0f, scenario == 1, false, err), "its send to the bus, " + juce::String (scenario == 1 ? "pre" : "post") + "-fader");
    }
    else if (scenario == 2)
    {
        test::check (s.addTrack (low, "Dry", err) && s.addTrack (sine, "Latent", err) && s.addPlugin (1, "test delay", -1, err), "a dry track and a track with 64 samples");
        s.tracks[0]->gainDb = -3.0f;
        const int bus = s.addBusTrack ("Bus", err);
        test::check (bus == 2 && s.addPlugin (bus, "test late", -1, err) && s.setTrackSend (0, bus, -6.0f, false, false, err), "a bus with the latent plugin, fed by a post-fader send");
    }
    else
    {
        test::check (s.addTrack (sine, "Latent", err) && s.addPlugin (0, "test late", -1, err), "a latent track (100 samples) on the Master");
        test::check (s.addTrack (low, "Dry", err), "a dry track");
        s.tracks[1]->gainDb = -3.0f;
        const int busA = s.addBusTrack ("Bus A", err);
        test::check (busA == 2 && s.addPlugin (busA, "test delay", -1, err), "bus A with 64 samples of latency");
        const int busB = s.addBusTrack ("Bus B", err);
        test::check (busB == 3 && s.setTrackOutput (busA, busB, err) && s.setTrackOutput (1, busA, err), "bus A feeds bus B, and the dry track feeds bus A");
        test::check (s.setTrackSend (1, busB, -6.0f, false, false, err), "the dry track also sends to bus B (whose input is 64 samples late)");
    }
}

// Plays `s` block by block from sample 0 in calls of 37 samples (no latency is a multiple of it), then renders it without stems. The
// real-time output at t is mix.wav at t - maxLatency(): the whole session is delayed by its longest route, and must not be otherwise.
// The two sum the same signals in a different order (the render by stem time, the live output by block time), so a sample can differ
// by a rounding step; a one-sample misalignment differs by about 0.06 here, so the bound of 1e-6 still catches any misalignment.
inline void checkRouteParity (Session& s, const juce::String& tag, const std::string& what)
{
    constexpr int blockSize = 37;
    const juce::int64 most = s.maxLatency();
    s.prepare (false);
    const juce::int64 total = s.length() + most;
    const int blocks = (int) ((total + blockSize - 1) / blockSize);
    juce::AudioBuffer<float> live (2, blockSize);
    juce::AudioBuffer<float> played (2, blocks * blockSize);
    played.clear();
    for (int b = 0; b < blocks; ++b)
    {
        s.processBlock (live, (juce::int64) b * blockSize);
        for (int ch = 0; ch < 2; ++ch)
            played.copyFrom (ch, b * blockSize, live, ch, 0, blockSize);
    }

    RenderOptions o;
    o.folder = tempFolder().getChildFile ("route-" + tag);
    o.writeStems = false;
    RenderResult r;
    juce::String err;
    test::check (s.renderStems (o, r, err), juce::String ("the render of " + what + ": ").toStdString() + err.toStdString());
    const auto mix = readWav (o.folder.getChildFile ("mix.wav"));
    int misaligned = 0, first = -1;
    float peak = 0.0f, worst = 0.0f;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < mix.getNumSamples(); ++i)
        {
            const float live1 = played.getSample (ch, (int) most + i), rendered = mix.getSample (ch, i);
            peak = juce::jmax (peak, std::abs (rendered));
            worst = juce::jmax (worst, std::abs (live1 - rendered));
            if (std::abs (live1 - rendered) > 1e-6f && ++misaligned == 1)
                first = i;
        }
    test::check (most > 0 && mix.getNumSamples() == s.length() && peak > 0.05f && misaligned == 0,
                 test::fmt ("%s: processBlock is the render delayed by %d samples (%d samples off by more than 1e-6, first at %d; largest difference %.2e; mix peak %.3f)",
                             what.c_str(), (int) most, misaligned, first, worst, peak));
}

// Counts the allocations made on the thread that is counting (the callback's thread, while the probe is on).
namespace allocationProbe
{
    inline thread_local bool counting = false;
    inline thread_local std::size_t allocations = 0;
    // every thread counts (the scheduler's workers included) while this is set; the count is shared
    inline std::atomic<bool> everyThread { false };
    inline std::atomic<std::size_t> everyThreadCount { 0 };
}

// The engine-stats checks' session: "Light" is a track with a clip and no plugin, "Heavy" a track with a clip and a Test Gain that spins
// `heavyBusyMs` in every block (0 for none), so one track is clearly the slowest. The rate is the clips' (48000).
inline void buildEngineSession (Session& s, const juce::String& tag, double heavyBusyMs)
{
    test::addTestPlugins (s.catalog);
    juce::String err;
    const auto wav = makeWav (tag + ".wav", 48000.0, 2, 48000, 0.5f, 440.0);
    test::check (s.addTrack (wav, "Light", err) && s.addTrack (wav, "Heavy", err) && s.addPlugin (1, "Test Gain", -1, err),
                 "the engine session: a light and a heavy track, the heavy one with a Test Gain: " + err);
    if (auto* gain = dynamic_cast<test::GainPlugin*> (s.tracks[1]->chain[0]->instance.get()))
        gain->busyMs = heavyBusyMs;
    else
        test::check (false, "the Test Gain on the heavy track is a GainPlugin");
    s.prepare (false);
}

// processBlock over `blocks` blocks of `frames` frames from the start, as the device's callback gives them.
inline void runEngineBlocks (Session& s, int blocks, int frames)
{
    juce::AudioBuffer<float> out (2, frames);
    for (int b = 0; b < blocks; ++b)
        s.processBlock (out, (juce::int64) b * frames);
}

// The node called `name` in the session's list (engineNodesLocked), or a node with an empty name when there is none.
inline Session::EngineNodeReport engineNode (Session& s, const juce::String& name)
{
    const juce::ScopedLock sl (s.lock);
    for (const auto& node : s.engineNodesLocked())
        if (node.name == name)
            return node;
    return {};
}

inline juce::File schedulerWav (const juce::String& name, double freq, float level)
{
    return makeWav (name, 48000.0, 2, 9600, level, freq);
}

// The scheduler project: 0..7 tracks (0 is the sidechain source, 7 has the sidechain), 8 and 9 buses. Tracks 0-3 feed bus 8, 4-7 master; 2
// sends post-fader to bus 9, 3 pre-fader to bus 9 and 8 and post to 9. Track 1 has a thread probe, 5 a second one, 6 the serial-only probe.
inline void buildSchedulerSession (Session& s, const juce::String& tag)
{
    s.catalog.addInternal (test::GainPlugin::description ("Test Late"), [] (double, int) { return std::make_unique<test::GainPlugin> ("Test Late", 100); });
    s.catalog.addInternal (test::ThreadProbePlugin::description ("Thread Probe"), [] (double, int) { return std::make_unique<test::ThreadProbePlugin> ("Thread Probe"); });
    s.catalog.addInternal (test::ThreadProbePlugin::description ("Hestia Probe"), [] (double, int) { return std::make_unique<test::ThreadProbePlugin> ("Hestia Probe"); });
    test::addTestPlugins (s.catalog);
    test::addSidechainPlugin (s.catalog);
    juce::String err;
    for (int i = 0; i < 8; ++i)
    {
        const auto file = schedulerWav (tag + "-" + juce::String (i) + ".wav", 200.0 + 170.0 * i, 0.2f + 0.05f * (float) i);
        test::check (s.addTrack (file, "T" + juce::String (i), err), "scheduler track " + juce::String (i) + ": " + err);
        s.tracks[(size_t) i]->gainDb = -1.5f * (float) i;
        s.tracks[(size_t) i]->pan = (i % 2 == 0) ? -0.3f : 0.4f;
    }
    test::check (s.addPlugin (0, "test late", -1, err) && s.addPlugin (2, "test late", -1, err) && s.addPlugin (3, "test delay", -1, err), "latent plugins: " + err);
    test::check (s.addPlugin (1, "thread probe", -1, err) && s.addPlugin (4, "thread probe", -1, err) && s.addPlugin (5, "thread probe", -1, err), "thread probes: " + err);
    test::check (s.addPlugin (6, "hestia probe", -1, err), "a serial-only plugin: " + err);
    test::check (s.addPlugin (7, "test sidechain", -1, err) && s.setSlotSidechain (7, 0, 0, err), "a sidechain from track 0: " + err);
    const int busA = s.addBusTrack ("Bus A", err);
    const int busB = s.addBusTrack ("Bus B", err);
    test::check (busA == 8 && busB == 9, "two buses");
    for (int i = 0; i < 4; ++i)
        test::check (s.setTrackOutput (i, busA, err), "track " + juce::String (i) + " feeds bus A: " + err);
    test::check (s.setTrackSend (2, busB, -6.0f, false, false, err), "track 2 sends to bus B post-fader: " + err);
    test::check (s.setTrackSend (3, busB, -4.0f, true, false, err) && s.setTrackSend (3, busA, -9.0f, true, false, err), "track 3 sends pre-fader to both buses: " + err);
    test::check (s.setTrackSend (5, busB, -3.0f, false, false, err), "track 5 sends to bus B: " + err);
    s.prepare (false);
}

// Runs `blocks` blocks of `frames` frames from the start and returns the output's samples, two channels, one after the other. `toggleEvery`
// flips the setting every that many blocks (0: never), so a switch lands between blocks.
inline std::vector<float> runScheduler (Session& s, int frames, int blocks, int toggleEvery = 0)
{
    std::vector<float> all;
    juce::AudioBuffer<float> out (2, frames);
    const bool first = s.parallelTracks();
    for (int b = 0; b < blocks; ++b)
    {
        if (toggleEvery > 0 && b > 0 && b % toggleEvery == 0)
            s.setParallelTracks (! s.parallelTracks());
        s.processBlock (out, (juce::int64) b * frames);
        for (int ch = 0; ch < 2; ++ch)
            all.insert (all.end(), out.getReadPointer (ch), out.getReadPointer (ch) + frames);
    }
    s.setParallelTracks (first);
    return all;
}

inline bool sameBits (const std::vector<float>& a, const std::vector<float>& b)
{
    return a.size() == b.size() && (a.empty() || std::memcmp (a.data(), b.data(), a.size() * sizeof (float)) == 0);
}

// The index of the first sample that differs (-1: none), and the two values there, for a failure message.
inline std::size_t firstDifference (const std::vector<float>& a, const std::vector<float>& b, float& va, float& vb)
{
    const auto n = juce::jmin (a.size(), b.size());
    for (std::size_t i = 0; i < n; ++i)
        if (std::memcmp (&a[i], &b[i], sizeof (float)) != 0)
        {
            va = a[i];
            vb = b[i];
            return i;
        }
    return a.size() == b.size() ? (std::size_t) -1 : n;
}

inline juce::MemoryBlock fileBytes (const juce::File& f)
{
    juce::MemoryBlock m;
    f.loadFileAsData (m);
    return m;
}

// The other program of [125]: changes the settings file and takes its time over it.
inline int holdSettings (const juce::File& file)
{
    Settings().saveShared (file, [&file] (Settings& st)
    {
        file.getSiblingFile ("held").create();
        juce::Thread::sleep (600);
        st.addRecent ("/from/the/other.olympus");
    });
    return 0;
}
