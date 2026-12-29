// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Looking for the sounds a plugin has on this machine: editing the sound's name in the plugin's state, and reading the registrations of sample libraries.

#include "SoundDetect.h"
#include "SoundLibrary.h"

#if JUCE_MAC
 #include <CoreFoundation/CoreFoundation.h>
#endif

#include <cstring>
#include <optional>

namespace olympus::detect
{
std::vector<Way> knownWays()
{
    std::vector<Way> ways;
    Way bass;
    bass.plugin = "MODO BASS 2";
    bass.property = "BassModel";
    bass.sounds = { "'60s P-Bass", "'70s P-Bass", "'70s J-Bass", "Modern J-Bass", "Devil Bass", "Bass Man 5", "Rick n' Bass", "Studio Bass", "Violin Bass", "Thunder Bass", "Japan Bass",
                    "Flame Bass", "Imperial Bass", "Metal Bass", "Studio Upright", "Rockabilly", "Fretless Jazz", "Punk Bass", "Fretless Man", "Longhorn", "Miller", "Paraffina" };
    ways.push_back (bass);
    Way sampler;
    sampler.plugin = "Kontakt";
    sampler.folder = juce::File ("/Library/Preferences");
    sampler.prefix = "com.native-instruments.";
    sampler.marks = { "HU", "JDX" };
    ways.push_back (sampler);
    return ways;
}

const Way* wayFor (const std::vector<Way>& ways, const juce::String& plugin)
{
    for (const auto& w : ways)
        if (library::words (plugin).startsWith (library::words (w.plugin))) return &w;
    return nullptr;
}

namespace
{
// Where a text value lies in a value tree's bytes: its name, 0, the number of bytes of the length (1), the length, the type (5: text), the text, 0.
struct Place { size_t length, text, end; };
std::optional<Place> find (const juce::MemoryBlock& bytes, const juce::String& property)
{
    const auto* d = static_cast<const juce::uint8*> (bytes.getData());
    const size_t size = bytes.getSize(), name = property.getNumBytesAsUTF8() + 1; // with its 0, so a longer name does not match
    for (size_t i = 0; property.isNotEmpty() && i + name + 4 <= size; ++i)
    {
        if (std::memcmp (d + i, property.toRawUTF8(), name) != 0 || (i > 0 && juce::CharacterFunctions::isLetterOrDigit ((char) d[i - 1]))) continue;
        const size_t at = i + name, length = d[at + 1], end = at + 2 + length; // the length counts the type and the 0
        if (d[at] == 1 && d[at + 2] == 5 && length >= 2 && end <= size && d[end - 1] == 0) return Place { at + 1, at + 3, end };
    }
    return {};
}

// A plugin of the older kind wrapped into the newer writes its chunk behind two sizes (big-endian) that count it.
void growWrapper (juce::MemoryBlock& bytes, int by)
{
    auto* d = static_cast<juce::uint8*> (bytes.getData());
    if (bytes.getSize() < 176 || std::memcmp (d, "VstW", 4) != 0 || std::memcmp (d + 16, "CcnK", 4) != 0 || std::memcmp (d + 24, "FBCh", 4) != 0) return;
    for (const size_t at : { (size_t) 20, (size_t) 172 })
    {
        const auto v = juce::ByteOrder::swapIfLittleEndian ((juce::uint32) ((int) juce::ByteOrder::bigEndianInt (d + at) + by));
        std::memcpy (d + at, &v, 4);
    }
}

// A hosted plugin's state is XML around the plugin's own bytes; any other is those bytes. `inner` gets them, and the element they came from (null: no XML).
juce::XmlElement* open (const juce::MemoryBlock& state, std::unique_ptr<juce::XmlElement>& xml, juce::MemoryBlock& inner)
{
    xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize());
    auto* component = xml != nullptr ? xml->getChildByName ("IComponent") : nullptr;
    if (component == nullptr || ! inner.fromBase64Encoding (component->getAllSubText().trim()))
    {
        inner = state;
        return nullptr;
    }
    return component;
}
} // namespace

juce::String textInState (const juce::MemoryBlock& state, const juce::String& property)
{
    std::unique_ptr<juce::XmlElement> xml;
    juce::MemoryBlock inner;
    open (state, xml, inner);
    const auto at = find (inner, property);
    return at ? juce::String::fromUTF8 (static_cast<const char*> (inner.getData()) + at->text, (int) (at->end - 1 - at->text)) : juce::String();
}

juce::MemoryBlock withTextInState (const juce::MemoryBlock& state, const juce::String& property, const juce::String& text)
{
    std::unique_ptr<juce::XmlElement> xml;
    juce::MemoryBlock inner;
    auto* component = open (state, xml, inner);
    const auto at = find (inner, property);
    const size_t bytes = text.getNumBytesAsUTF8() + 1; // with its 0
    if (! at || bytes + 1 > 127) return {};
    juce::MemoryBlock out (inner.getData(), at->text);
    static_cast<juce::uint8*> (out.getData())[at->length] = (juce::uint8) (bytes + 1);
    out.append (text.toRawUTF8(), bytes);
    out.append (static_cast<const char*> (inner.getData()) + at->end, inner.getSize() - at->end);
    growWrapper (out, (int) out.getSize() - (int) inner.getSize());
    if (component == nullptr) return out;
    component->deleteAllTextElements();
    component->addTextElement (out.toBase64Encoding());
    juce::MemoryBlock whole;
    juce::AudioProcessor::copyXmlToBinary (*xml, whole);
    return whole;
}

Found askPlugin (juce::AudioProcessor& plugin, const Way& way, const std::function<void()>& settle)
{
    Found f;
    juce::MemoryBlock start;
    plugin.getStateInformation (start);
    if (textInState (start, way.property).isEmpty())
    {
        f.problem = "its state does not name the sound it plays the way the version this was written for did";
        return f;
    }
    const auto kept = [&] (const juce::String& sound)
    {
        const auto state = withTextInState (start, way.property, sound);
        plugin.setStateInformation (state.getData(), (int) state.getSize());
        settle();
        juce::MemoryBlock now;
        plugin.getStateInformation (now);
        return textInState (now, way.property);
    };
    const juce::String madeUp ("No Such Sound");
    const auto fallback = kept (madeUp); // what it goes back to
    if (fallback != madeUp)
    {
        juce::StringArray refused;
        for (const auto& s : way.sounds)
            (kept (s) == s ? f.have : refused).add (s);
        // A plugin that is slow to change still plays the sound before, which looks like a refusal. So each is asked for again from a sound that is
        // taken and is not the one it goes back to: a refusal is then seen as a move. With no such sound the caution below stands.
        juce::String from;
        for (const auto& s : f.have)
            if (from.isEmpty() && s != fallback) from = s;
        for (const auto& s : refused)
            (from.isEmpty() || (kept (from) == from && kept (s) == fallback) ? f.missing : f.unsure).add (s);
    }
    if (fallback == madeUp || kept (madeUp) == madeUp)
    {
        f = {};
        f.problem = "it keeps the name of a sound that does not exist, so what it keeps says nothing about what the user has";
    }
    else if (f.have.isEmpty() || (f.have.size() == 1 && f.have[0] == fallback))
        // the smallest edition looks like this, and so does a version that ignores the names
        f.caution = "It took no sound but the one it goes back to: either the user has only that one, or this version cannot be asked this way.";
    return f;
}

juce::String folderPath (const juce::String& written)
{
    if (written.startsWithChar ('/') || ! written.containsChar (':')) return written;
    // the first part is the disk; '/' and ':' change places between the two ways of writing a name
    return "/Volumes/" + written.replaceCharacters (":/", "/:");
}

#if JUCE_MAC
namespace
{
// A registration's folder, when it has all the marks; nullopt when it is no library's, or cannot be read. The marks' values are not looked at.
std::optional<juce::String> libraryFolder (const juce::File& file, const juce::StringArray& marks)
{
    juce::MemoryBlock bytes;
    if (file.getSize() > 1 << 20 || ! file.loadFileAsData (bytes)) return {};
    const auto data = CFDataCreate (nullptr, static_cast<const UInt8*> (bytes.getData()), (CFIndex) bytes.getSize());
    if (data == nullptr) return {};
    const auto plist = CFPropertyListCreateWithData (nullptr, data, kCFPropertyListImmutable, nullptr, nullptr); // binary or XML
    CFRelease (data);
    if (plist == nullptr) return {};
    std::optional<juce::String> folder;
    if (CFGetTypeID (plist) == CFDictionaryGetTypeID())
    {
        const auto dictionary = static_cast<CFDictionaryRef> (plist);
        bool all = true;
        for (const auto& m : marks)
        {
            const auto key = m.toCFString();
            all = all && CFDictionaryContainsKey (dictionary, key);
            CFRelease (key);
        }
        const auto value = CFDictionaryGetValue (dictionary, CFSTR ("ContentDir"));
        if (all) folder = value != nullptr && CFGetTypeID (value) == CFStringGetTypeID() ? juce::String::fromCFString (static_cast<CFStringRef> (value)) : juce::String();
    }
    CFRelease (plist);
    return folder;
}
} // namespace

Found readRegistrations (const Way& way)
{
    Found f;
    auto files = way.folder.findChildFiles (juce::File::findFiles, false, way.prefix + "*.plist");
    files.sort();
    for (const auto& file : files)
        if (const auto folder = libraryFolder (file, way.marks))
        {
            const auto name = file.getFileNameWithoutExtension().substring (way.prefix.length());
            const auto path = folderPath (*folder);
            const bool there = juce::File::isAbsolutePath (path) && juce::File (path).isDirectory();
            (there ? f.have : f.notOnDisk).add (name);
        }
    if (f.have.isEmpty() && f.notOnDisk.isEmpty()) f.problem = "no library is registered in " + way.folder.getFullPathName();
    else f.caution = "These are the libraries registered on this machine. One that is not here may still be there: libraries without a registration are not seen, and a registration is no proof of a licence.";
    return f;
}
#else
Found readRegistrations (const Way&)
{
    Found f;
    f.problem = "the registrations of sample libraries are only read on macOS";
    return f;
}
#endif
} // namespace olympus::detect
