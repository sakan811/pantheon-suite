// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Loads one built plugin of the suite, AU or VST3, as a DAW does, opens its window and works its real controls: what a person was asked to try in a DAW.
//
//   OlympusDawProbe <plugin.vst3 | plugin.component> <work folder> <check>...
//     undo        a preset, the A / B switch and a pasted reference are one UNDO each, in the plugin's window and in what the host reads
//     reference   save, close and open a session that has a reference, with the window open and closed
//     rate        change the session's sample rate with a reference loaded, and again with its file moved away
//     presets     save, rename and delete a preset of one's own in the PRESET box
//     gone        open a session whose preset's file was deleted
//     keep        move every setting, save them as the preset "Kept" and leave its file (scripts/proofs/olympus-au-preset.py loads it)
//     dump        print what the window's controls are called
//   OlympusDawProbe read <picture>      the words in a picture that a check left in the work folder (gone.png, missing.png)
//
// The plugin is a real one in its own binary, so nothing of its code is reached: the controls are pressed through what they tell the system's
// screen readers, inside this process. An AU is registered for this process only, so nothing is installed. The clipboard, the file dialog and
// the "is this application in front" answer are this process's own too: the user's are not touched. The windows open off the screen. Run it with
// CFFIXED_USER_HOME set to a folder of its own, or the presets go to the user's (scripts/proofs/suite-daw.py does).

#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>

#import <AppKit/AppKit.h>
#import <AudioToolbox/AudioToolbox.h>
#import <Vision/Vision.h>
#import <objc/runtime.h>

#include <atomic>
#include <cmath>
#include <thread>

namespace
{
int failures = 0;

void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

template <class Condition>
bool waitFor (Condition condition, int ms = 4000)
{
    for (int waited = 0; waited < ms; waited += 40)
    {
        if (condition()) return true;
        pump (40);
    }
    return condition();
}

juce::String text (id value) { return [value isKindOfClass: [NSString class]] ? juce::String::fromUTF8 ([(NSString*) value UTF8String]) : juce::String(); }

// ---- this process's own clipboard, file dialog and place in front ---------------------------------------------------------------
NSPasteboard* ownPasteboard = nil;
juce::File chosenFile;

void replace (Class c, SEL name, id block)
{
    auto* method = class_getInstanceMethod (c, name);
    if (method == nullptr)
    {
        std::printf ("cannot replace %s\n", sel_getName (name)); // the user's own would be used: not to be run
        std::exit (2);
    }
    if (! class_addMethod (c, name, imp_implementationWithBlock (block), method_getTypeEncoding (method)))
        method_setImplementation (class_getInstanceMethod (c, name), imp_implementationWithBlock (block));
}

void keepToOurselves()
{
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy: NSApplicationActivationPolicyAccessory];
    ownPasteboard = [[NSPasteboard pasteboardWithUniqueName] retain];
    replace (object_getClass ([NSPasteboard class]), @selector (generalPasteboard), ^(id) { return ownPasteboard; });
    replace ([NSApplication class], @selector (isActive), ^BOOL (id) { return YES; }); // a menu closes when its application is not in front
    for (Class panel in @[ [NSSavePanel class], [NSOpenPanel class] ])
    {
        replace (panel, @selector (beginWithCompletionHandler:), ^(id, void (^done) (NSModalResponse)) { dispatch_async (dispatch_get_main_queue(), ^{ done (NSModalResponseOK); }); }); // later, as a person answers
        for (SEL show : { @selector (makeKeyAndOrderFront:), @selector (orderFront:) }) replace (panel, show, ^(id, id) {});
        replace (panel, @selector (orderFrontRegardless), ^(id) {});
    }
    replace ([NSOpenPanel class], @selector (URLs), ^(id) { return @[ [NSURL fileURLWithPath: @(chosenFile.getFullPathName().toRawUTF8())] ]; });
}

// ---- the controls, as a screen reader finds them ----------------------------------------------------------------------------------
void collect (id element, NSMutableArray* into, int depth = 0)
{
    if (element == nil || depth > 30 || [into indexOfObjectIdenticalTo: element] != NSNotFound) return;
    [into addObject: element];
    if ([element respondsToSelector: @selector (accessibilityChildren)])
        for (id child in [element accessibilityChildren]) collect (child, into, depth + 1);
    if ([element isKindOfClass: [NSView class]])
        for (NSView* child in [(NSView*) element subviews]) collect (child, into, depth + 1);
}

NSArray* controls()
{
    auto* all = [NSMutableArray array];
    for (NSWindow* window in [NSApp windows])
        if ([window isVisible]) collect ([window contentView], all);
    return all;
}

juce::String titleOf (id e) { return [e respondsToSelector: @selector (accessibilityTitle)] ? text ([e accessibilityTitle]) : juce::String(); }
juce::String valueOf (id e) { return [e respondsToSelector: @selector (accessibilityValue)] ? text ([e accessibilityValue]) : juce::String(); }
juce::String roleOf (id e) { return [e respondsToSelector: @selector (accessibilityRole)] ? text ([e accessibilityRole]) : juce::String(); }

id find (const std::function<bool (id)>& wanted)
{
    id found = nil;
    for (id e in controls())
        if (wanted (e)) found = e; // the last one: a menu or a box that opened after the window
    return found;
}

bool pressIt (id e)
{
    if (e == nil || ! [e respondsToSelector: @selector (accessibilityPerformPress)]) return false;
    const bool pressed = [e accessibilityPerformPress];
    pump (250);
    return pressed;
}

bool press (const juce::String& title)
{
    const bool pressed = pressIt (find ([&] (id e) { return titleOf (e) == title && [e respondsToSelector: @selector (accessibilityPerformPress)]; }));
    if (! pressed) std::printf ("    (no control called %s to press)\n", title.toRawUTF8());
    return pressed;
}

bool shows (const juce::String& part)
{
    return find ([&] (id e) { return titleOf (e).containsIgnoreCase (part) || valueOf (e).containsIgnoreCase (part); }) != nil;
}

void dump()
{
    for (id e in controls())
        if (titleOf (e).isNotEmpty() || valueOf (e).isNotEmpty())
            std::printf ("    %-22s '%s' = '%s'\n", roleOf (e).toRawUTF8(), titleOf (e).substring (0, 90).toRawUTF8(), valueOf (e).substring (0, 90).toRawUTF8());
}

// ---- the DAW ----------------------------------------------------------------------------------------------------------------------
constexpr int kBlock = 512;
constexpr double kInputHz = 300.0, kReferenceHz = 1000.0;

struct Host
{
    juce::AudioPluginFormatManager formats;
    juce::PluginDescription description;
    juce::String error;
    CFBundleRef bundle = nullptr;

    bool open (const juce::File& file)
    {
        formats.addFormat (std::make_unique<juce::VST3PluginFormat>());
        formats.addFormat (std::make_unique<juce::AudioUnitPluginFormat>());
        const bool au = file.hasFileExtension ("component");
        juce::OwnedArray<juce::PluginDescription> found;
        formats.getFormat (au ? 1 : 0)->findAllTypesForFile (found, au ? registered (file) : file.getFullPathName());
        if (found.isEmpty()) return false;
        description = *found[0];
        return true;
    }

    // The built component under a maker's code of our own, for this process: an installed copy of the same plugin is not what is loaded.
    juce::String registered (const juce::File& file)
    {
        bundle = CFBundleCreate (nullptr, (CFURLRef) [NSURL fileURLWithPath: @(file.getFullPathName().toRawUTF8())]);
        NSDictionary* info = bundle != nullptr ? [((NSDictionary*) CFBundleGetInfoDictionary (bundle))[@"AudioComponents"] firstObject] : nil;
        if (info == nil) return {};
        const auto code = [] (NSString* s) { return (OSType) juce::ByteOrder::bigEndianInt ([s UTF8String]); };
        AudioComponentDescription d {};
        d.componentType = code (info[@"type"]);
        d.componentSubType = code (info[@"subtype"]);
        d.componentManufacturer = code (@"Prob");
        const auto factory = (AudioComponentFactoryFunction) CFBundleGetFunctionPointerForName (bundle, (CFStringRef) info[@"factoryFunction"]);
        if (factory == nullptr || AudioComponentRegister (&d, (CFStringRef) info[@"name"], (UInt32) [info[@"version"] unsignedIntValue], factory) == nullptr) return {};
        return "AudioUnit:Effects/" + text (info[@"type"]) + "," + text (info[@"subtype"]) + ",Prob";
    }
};

// One track of the DAW: the plugin on it, the audio that runs through it in real time while the session is open, and its window.
struct Track : private juce::AudioPlayHead
{
    explicit Track (Host& host, double sampleRate = 48000.0)
    {
        plugin = host.formats.createPluginInstance (host.description, sampleRate, kBlock, host.error);
        if (plugin == nullptr) return;
        plugin->setPlayHead (this);
        play (sampleRate);
    }

    ~Track() override
    {
        stop();
        closeWindow();
        if (plugin != nullptr) plugin->releaseResources();
        plugin.reset();
        pump (60);
    }

    void play (double sampleRate)
    {
        rate = sampleRate;
        plugin->setRateAndBufferSizeDetails (rate, kBlock);
        plugin->prepareToPlay (rate, kBlock);
        running = true;
        audio = std::thread ([this]
        {
            juce::AudioBuffer<float> buffer (std::max (plugin->getTotalNumInputChannels(), plugin->getTotalNumOutputChannels()), kBlock);
            juce::MidiBuffer midi;
            double next = juce::Time::getMillisecondCounterHiRes();
            while (running)
            {
                const auto at = position.load();
                buffer.clear();
                for (int c = 0; c < std::min (2, buffer.getNumChannels()); ++c)
                    for (int i = 0; i < kBlock; ++i)
                        buffer.setSample (c, i, 0.1f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * kInputHz * (double) (at + i) / rate));
                midi.clear();
                {
                    const juce::ScopedLock sl (plugin->getCallbackLock());
                    plugin->processBlock (buffer, midi);
                }
                {
                    const juce::ScopedLock sl (heardLock);
                    heard.insert (heard.end(), buffer.getReadPointer (0), buffer.getReadPointer (0) + kBlock);
                    if (heard.size() > 1 << 16) heard.erase (heard.begin(), heard.end() - (1 << 15));
                }
                position = at + kBlock;
                next += 1000.0 * kBlock / rate;
                if (const double wait = next - juce::Time::getMillisecondCounterHiRes(); wait > 0) std::this_thread::sleep_for (std::chrono::microseconds ((int) (wait * 1000)));
            }
        });
    }

    void stop()
    {
        running = false;
        if (audio.joinable()) audio.join();
    }

    void changeRate (double sampleRate)
    {
        stop();
        plugin->releaseResources();
        play (sampleRate);
    }

    // How loud `hz` is in the last fifth of a second that came out, as the amplitude of a sine.
    double amplitude (double hz)
    {
        const juce::ScopedLock sl (heardLock);
        const auto n = std::min (heard.size(), (size_t) (rate * 0.2));
        double re = 0, im = 0;
        for (size_t i = 0; i < n; ++i)
        {
            const double x = heard[heard.size() - n + i], p = 2.0 * juce::MathConstants<double>::pi * hz * (double) i / rate, w = 1.0 - std::cos (2.0 * juce::MathConstants<double>::pi * (double) i / (double) n);
            re += w * x * std::cos (p);
            im += w * x * std::sin (p);
        }
        return n == 0 ? 0.0 : 2.0 * std::sqrt (re * re + im * im) / (double) n;
    }
    bool finite()
    {
        const juce::ScopedLock sl (heardLock);
        return std::all_of (heard.begin(), heard.end(), [] (float x) { return std::isfinite (x); });
    }
    bool hearsReference() { return amplitude (kReferenceHz) > 0.01 && amplitude (kInputHz) < amplitude (kReferenceHz) * 0.05; }
    bool hearsTrack() { return amplitude (kInputHz) > 0.01 && amplitude (kReferenceHz) < amplitude (kInputHz) * 0.05; }

    void openWindow()
    {
        window = std::make_unique<juce::Component>();
        editor.reset (plugin->createEditorAndMakeActive());
        if (editor == nullptr) return;
        window->setSize (editor->getWidth(), editor->getHeight());
        window->addAndMakeVisible (*editor);
        window->setTopLeftPosition (-6000, 200);
        window->addToDesktop (juce::ComponentPeer::windowIsTemporary);
        window->setVisible (true);
        pump (400);
    }
    void closeWindow()
    {
        editor.reset();
        window.reset();
        pump (100);
    }

    // The settings as the host reads them. The wrapper's MIDI controllers are not the plugin's.
    juce::StringArray settings()
    {
        juce::StringArray list;
        for (auto* p : plugin->getParameters())
            if (! p->getName (100).startsWith ("MIDI CC ")) list.add (p->getName (60) + "=" + juce::String (p->getValue(), 4));
        return list;
    }

    juce::MemoryBlock save()
    {
        juce::MemoryBlock state;
        plugin->getStateInformation (state);
        return state;
    }

    // What the plugin itself wrote, out of the format's wrapping.
    std::unique_ptr<juce::XmlElement> written()
    {
        const auto state = save();
        juce::MemoryBlock own;
        if (id plist = [NSPropertyListSerialization propertyListWithData: [NSData dataWithBytes: state.getData() length: state.getSize()] options: 0 format: nil error: nil];
            [plist isKindOfClass: [NSDictionary class]])
        {
            NSData* data = ((NSDictionary*) plist)[@"jucePluginState"];
            own.append (data.bytes, data.length);
        }
        else if (const auto xml = juce::AudioProcessor::getXmlFromBinary (state.getData(), (int) state.getSize()))
            if (const auto* component = xml->getChildByName ("IComponent"))
                own.fromBase64Encoding (component->getAllSubText());
        return juce::AudioProcessor::getXmlFromBinary (own.getData(), (int) own.getSize());
    }
    juce::String property (const juce::String& name)
    {
        const auto xml = written();
        return xml != nullptr ? xml->getStringAttribute (name) : juce::String();
    }

    std::unique_ptr<juce::AudioPluginInstance> plugin;
    double rate = 0;
    std::unique_ptr<juce::Component> window;
    std::unique_ptr<juce::AudioProcessorEditor> editor;

private:
    juce::Optional<PositionInfo> getPosition() const override
    {
        PositionInfo info;
        info.setTimeInSamples (position.load());
        info.setTimeInSeconds ((double) position.load() / rate);
        info.setBpm (120.0);
        info.setIsPlaying (true);
        return info;
    }

    std::thread audio;
    std::atomic<bool> running { false };
    std::atomic<juce::int64> position { 0 };
    juce::CriticalSection heardLock;
    std::vector<float> heard;
};

// ---- what a user does in the window -------------------------------------------------------------------------------------------------
// The PRESET box: the drop-down list that shows `now`.
id presetBox (const juce::String& now) { return find ([&] (id e) { return roleOf (e) != "AXMenuItem" && (roleOf (e) == "AXPopUpButton" || roleOf (e) == "AXComboBox") && valueOf (e) == now; }); }
bool presetShown (const juce::String& now) { return waitFor ([&] { return presetBox (now) != nil; }); }

// What the box shows in a new session. A VST3 with one program tells the host no name for it.
juce::String firstPreset (Track& t)
{
    const auto name = t.plugin->getProgramName (0);
    return name.isNotEmpty() ? name : juce::String ("Default");
}

bool choose (const juce::String& now, const juce::String& item)
{
    if (! pressIt (presetBox (now)))
    {
        std::printf ("    (no PRESET box that shows %s)\n", now.toRawUTF8());
        return false;
    }
    return pressIt (find ([&] (id e) { return roleOf (e) == "AXMenuItem" && titleOf (e).startsWith (item); }));
}

bool typeName (const juce::String& name)
{
    id field = find ([] (id e) { return roleOf (e) == "AXTextField" || roleOf (e) == "AXTextArea"; });
    if (field == nil) return false;
    [field setAccessibilityValue: @(name.toRawUTF8())];
    pump (60);
    return press ("OK");
}

// What Themis' Copy EQ puts in the clipboard: a band and a target curve.
juce::String copiedFromThemis()
{
    juce::String t = "pantheon-bands 1\nbell freq=270 gain=-2.5 q=1.40 place=stereo\ncurve f0=20 oct=6 name=Modern_Pop db=";
    for (int i = 0; i < 61; ++i) t << (i ? "," : "") << juce::String (3.0 - 0.1 * i, 2);
    return t;
}
void copy (const juce::String& t)
{
    [ownPasteboard clearContents];
    [ownPasteboard setString: @(t.toRawUTF8()) forType: NSPasteboardTypeString];
}

// The window's picture, for what is painted and no control says.
void draw (Track& t, const juce::File& picture)
{
    NSView* view = (NSView*) t.window->getWindowHandle();
    const auto size = [view bounds].size; // twice as large as the screen may show it, so that small print can be read
    NSBitmapImageRep* image = [[[NSBitmapImageRep alloc] initWithBitmapDataPlanes: nullptr pixelsWide: (NSInteger) size.width * 2 pixelsHigh: (NSInteger) size.height * 2 bitsPerSample: 8
                                                                 samplesPerPixel: 4 hasAlpha: YES isPlanar: NO colorSpaceName: NSDeviceRGBColorSpace bytesPerRow: 0 bitsPerPixel: 0] autorelease];
    [image setSize: size];
    [view cacheDisplayInRect: [view bounds] toBitmapImageRep: image];
    [[image representationUsingType: NSBitmapImageFileTypePNG properties: @{}] writeToFile: @(picture.getFullPathName().toRawUTF8()) atomically: YES];
}

// The words that can be read in it, by the system's own text recognition. A run of its own: it wants the user's own home folder, for its models.
juce::String readFrom (const juce::File& picture)
{
    VNRecognizeTextRequest* request = [[[VNRecognizeTextRequest alloc] init] autorelease];
    request.recognitionLevel = VNRequestTextRecognitionLevelAccurate;
    request.usesLanguageCorrection = NO;
    VNImageRequestHandler* handler = [[[VNImageRequestHandler alloc] initWithURL: [NSURL fileURLWithPath: @(picture.getFullPathName().toRawUTF8())] options: @{}] autorelease];
    [handler performRequests: @[ request ] error: nil];
    juce::StringArray lines;
    for (VNRecognizedTextObservation* line in request.results) lines.add (text ([[line topCandidates: 1] firstObject].string));
    return lines.joinIntoString (" | ");
}

juce::File makeReference (const juce::File& folder)
{
    const auto file = folder.getChildFile ("reference.wav");
    juce::AudioBuffer<float> b (2, 44100 * 20);
    for (int i = 0; i < b.getNumSamples(); ++i)
        for (int c = 0; c < 2; ++c) b.setSample (c, i, 0.25f * (float) std::sin (2.0 * juce::MathConstants<double>::pi * kReferenceHz * i / 44100.0));
    file.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::OutputStream> stream (file.createOutputStream());
    if (auto writer = wav.createWriterFor (stream, juce::AudioFormatWriterOptions {}.withSampleRate (44100.0).withNumChannels (2).withBitsPerSample (24)))
        writer->writeFromAudioSampleBuffer (b, 0, b.getNumSamples());
    return file;
}

// Presses LOAD and gives the dialog the file.
bool loadReference (const juce::File& file)
{
    chosenFile = file;
    const bool pressed = press ("LOAD");
    pump (1500);
    return pressed;
}

bool pressRef() { return pressIt (find ([] (id e) { return titleOf (e) == "REF" || titleOf (e) == "REF (B)"; })); }

bool hasProperty (Track& t, const juce::String& name) { return t.property (name).isNotEmpty(); }

// ---- the checks -----------------------------------------------------------------------------------------------------------------------
const char* const kCurve = "referenceCurve"; // where Apollo and Iris keep a pasted reference in the session

void oneUndo (Track& t, const juce::String& what, const std::function<bool()>& act, const std::function<juce::String()>& also = [] { return juce::String(); })
{
    pump (700); // the plugin writes a change down up to half a second late
    const auto before = t.settings();
    const auto alsoBefore = also();
    const bool did = act();
    pump (700);
    const auto after = t.settings();
    const auto alsoAfter = also();
    check (did && (after != before || alsoAfter != alsoBefore), what + ": it changes what the host reads");
    press ("UNDO");
    pump (300);
    check (t.settings() == before && also() == alsoBefore, "... and one UNDO takes all of it back");
    press ("REDO");
    pump (300);
    check (t.settings() == after && also() == alsoAfter, "... and one REDO brings it again");
}

void undo (Host& host, const juce::File&)
{
    Track t (host);
    t.openWindow();
    const auto first = firstPreset (t), other = t.plugin->getProgramName (t.plugin->getNumPrograms() > 3 ? 3 : 1);
    oneUndo (t, "the preset " + other, [&] { return choose (first, other); });
    check (presetShown (other), "the PRESET box shows " + other);
    press ("B"); // B begins as a copy of A: another preset makes the two differ
    choose (other, first);
    press ("A");
    oneUndo (t, "the A / B switch", [] { return press ("B"); });
    copy (copiedFromThemis());
    oneUndo (t, "a pasted reference", [] { return press ("PASTE"); }, [&] { return t.property (kCurve); });
    check (hasProperty (t, kCurve), "and the session holds the pasted curve");
}

void reference (Host& host, const juce::File& folder)
{
    const bool byFile = host.description.name.startsWith ("Hermes");
    const auto file = byFile ? makeReference (folder) : juce::File();
    for (const bool openAtSave : { true, false })
    {
        juce::MemoryBlock session;
        juce::String curve;
        {
            Track t (host);
            t.openWindow();
            if (byFile) { loadReference (file); pressRef(); }
            else { copy (copiedFromThemis()); press ("PASTE"); pump (700); }
            if (! openAtSave) t.closeWindow();
            curve = t.property (byFile ? "refPath" : kCurve);
            session = t.save();
        }
        for (const bool openAfter : { true, false })
        {
            const juce::String how = juce::String ("saved with the window ") + (openAtSave ? "open" : "closed") + ", opened with it " + (openAfter ? "open" : "closed");
            Track t (host);
            if (openAfter) t.openWindow();
            t.plugin->setStateInformation (session.getData(), (int) session.getSize());
            pump (400);
            check (curve.isNotEmpty() && t.property (byFile ? "refPath" : kCurve) == curve, how + ": the reference is there");
            if (byFile) check (waitFor ([&] { return t.hearsReference(); }), "... and it is what REF plays");
            if (! openAfter) t.openWindow();
            check (shows (firstPreset (t)) && t.finite(), "... and the window opens on it");
        }
    }
}

void rate (Host& host, const juce::File& folder)
{
    const auto file = makeReference (folder);
    Track t (host);
    t.openWindow();
    loadReference (file);
    pressRef();
    check (waitFor ([&] { return t.hearsReference(); }), "at 48000 Hz REF plays the reference, a tone of 1000 Hz");
    for (const double hz : { 96000.0, 44100.0 })
    {
        t.changeRate (hz);
        pump (1200);
        if (! t.hearsReference()) pressRef(); // Themis switches it off while it reads the file again
        check (waitFor ([&] { return t.hearsReference(); }), "the session goes to " + juce::String ((int) hz) + " Hz: the reference plays on, still 1000 Hz");
    }
    file.moveFileTo (folder.getChildFile ("moved.wav"));
    t.changeRate (48000.0);
    pump (1500);
    check (t.finite() && t.hearsTrack(), "its file is moved away and the rate changes: the track is heard, not the reference at a wrong speed");
    draw (t, folder.getChildFile ("missing.png")); // the caller reads there what is wrong
    t.closeWindow();
    t.openWindow();
    check (t.finite(), "... and the window can be closed and opened");
}

juce::Array<juce::File> presetFiles() { return juce::File::getSpecialLocation (juce::File::userApplicationDataDirectory).getChildFile ("Pantheon").findChildFiles (juce::File::findFiles, true, "*.xml"); }

const juce::String kLong = "A preset name that is as long as it gets"; // 40 characters

void presets (Host& host, const juce::File&)
{
    Track t (host);
    t.openWindow();
    const auto first = firstPreset (t);
    check (choose (first, "Save current") && typeName ("Mine") && presetShown ("Mine"), "save: the box asks for a name and then shows it");
    check (presetFiles().size() == 1, "... and its file is there");
    const auto session = t.save();
    check (choose ("Mine", "Rename") && typeName ("Yours") && presetShown ("Yours") && presetFiles().size() == 1, "rename: the box shows the new name, and there is one file still");
    {
        Track other (host);
        other.openWindow();
        check (find ([] (id e) { return valueOf (e) == "Yours"; }) != nil && choose (first, "Yours"), "another track of the DAW lists it");
    }
    check (choose ("Yours", "Delete") && press ("Delete") && presetFiles().isEmpty() && presetBox ("Yours") == nil, "delete: it asks, the file goes and the box no longer shows it");
    t.plugin->setStateInformation (session.getData(), (int) session.getSize());
    check (presetShown ("(file gone) Mine"), "the session saved with it still opens, and says that its file is gone");
}

void keep (Host& host, const juce::File& folder)
{
    Track t (host);
    t.openWindow();
    const auto first = firstPreset (t);
    for (auto* p : t.plugin->getParameters()) p->setValueNotifyingHost (p->getDefaultValue() < 0.5f ? p->getDefaultValue() + 0.3f : p->getDefaultValue() - 0.3f);
    pump (700);
    check (choose (first, "Save current") && typeName ("Kept") && presetShown ("Kept") && presetFiles().size() == 1, "every setting is moved, and saved as a preset of one's own");
    // what the plugin itself sets when it is chosen: the values are then on their steps, which a value written by a DAW need not be
    check (choose ("Kept", first) && presetShown (first) && choose (first, "Kept") && presetShown ("Kept"), "another preset is chosen, and then this one");
    pump (700);
    juce::StringArray values;
    for (auto* p : t.plugin->getParameters()) values.add (p->getName (64) + "\t" + juce::String (p->getValue(), 6) + "\t" + p->getCurrentValueAsText());
    folder.getChildFile ("kept.txt").replaceWithText (values.joinIntoString ("\n"), false, false, "\n"); // what loading it must set
}

void gone (Host& host, const juce::File& folder)
{
    juce::MemoryBlock session;
    {
        Track t (host);
        t.openWindow();
        check (kLong.length() == 40 && choose (firstPreset (t), "Save current") && typeName (kLong) && presetShown (kLong), "a preset with a name of 40 characters is saved");
        session = t.save();
    }
    for (auto& f : presetFiles()) f.deleteFile();
    check (presetFiles().isEmpty(), "its file is deleted outside the DAW");
    Track t (host);
    t.plugin->setStateInformation (session.getData(), (int) session.getSize());
    t.openWindow();
    check (presetShown ("(file gone) " + kLong), "the session opens, and the box says \"(file gone)\" with the whole name");
    draw (t, folder.getChildFile ("gone.png"));
}
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0); // a crash in the plugin must not take the report with it
    if (argc == 3 && juce::String (argv[1]) == "read")
    {
        @autoreleasepool { std::printf ("%s\n", readFrom (juce::File (juce::String::fromUTF8 (argv[2]))).toRawUTF8()); }
        return 0;
    }
    if (argc < 4)
    {
        std::printf ("usage: OlympusDawProbe <plugin.vst3 | plugin.component> <work folder> <undo|reference|rate|presets|gone|keep|dump>...\n");
        return 2;
    }
    @autoreleasepool
    {
        juce::ScopedJuceInitialiser_GUI gui;
        keepToOurselves();
        Host host;
        const juce::File file (juce::String::fromUTF8 (argv[1])), folder (juce::String::fromUTF8 (argv[2]));
        if (! host.open (file))
        {
            std::printf ("no plugin found at %s\n", argv[1]);
            return 2;
        }
        for (int i = 3; i < argc; ++i)
        {
            const juce::String name (argv[i]);
            std::printf ("%s, %s: %s\n", host.description.name.toRawUTF8(), host.description.pluginFormatName.toRawUTF8(), argv[i]);
            if (Track t (host); t.plugin == nullptr)
            {
                std::printf ("instantiate failed: %s\n", host.error.toRawUTF8());
                return 2;
            }
            if (name == "undo") undo (host, folder);
            else if (name == "reference") reference (host, folder);
            else if (name == "rate") rate (host, folder);
            else if (name == "presets") presets (host, folder);
            else if (name == "gone") gone (host, folder);
            else if (name == "keep") keep (host, folder);
            else if (name == "dump") { Track t (host); t.openWindow(); dump(); }
            else return 2;
        }
    }
    std::printf ("DAW PROBE %s (%d failure%s)\n", failures == 0 ? "PASSED" : "FAILED", failures, failures == 1 ? "" : "s");
    return failures == 0 ? 0 : 1;
}
