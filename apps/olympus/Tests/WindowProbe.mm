// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Tries what the window's checks go round: a MIDI keyboard connected after the start is heard and recorded, and the real "Sounds I have" dialog
// fits its text and answers OK and Cancel.
//
//   CFFIXED_USER_HOME=<work folder> OlympusWindowProbe <work folder> [<picture.png>]
//
// The window runs with its own device manager on the machine's default output. What the mix made is looked at and then muted, so nothing is
// heard, and the device keeps its sample rate. The keyboard is a virtual MIDI port of this program, made when the window is up; while it is
// there, any other program that listens to every MIDI input hears its few notes too. The dialog gets its clicks and keys through its own window,
// inside this process, so nothing goes to another application. Settings, log and takes go to the work folder: it refuses to run when the home
// folder is not there. Ends with 0 when everything held, 77 without an output device, a virtual MIDI port or a screen session, 1 otherwise; the last line says what it saw.

#include "TestPlugin.h"
#include "UI/Arrange.h"
#include "UI/MainComponent.h"

#import <AppKit/AppKit.h>

#include <algorithm>
#include <atomic>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <optional>
#include <vector>

using namespace olympus;
using namespace olympus::gui;

namespace
{
// Private members this probe has to reach, named in an explicit instantiation (where the language checks no access): the device manager, or
// the mix could not be muted, and what the dialog draws, which it tells nobody the size of.
template <class Tag, typename Tag::Type member>
struct Reach { friend typename Tag::Type reach (Tag) { return member; } };
struct Manager { using Type = juce::AudioDeviceManager MainComponent::*; friend Type reach (Manager); };
struct Message { using Type = juce::TextLayout juce::AlertWindow::*; friend Type reach (Message); };
struct FieldNames { using Type = juce::StringArray juce::AlertWindow::*; friend Type reach (FieldNames); };
struct BoxNames { using Type = juce::StringArray juce::AlertWindow::*; friend Type reach (BoxNames); };
template struct Reach<Manager, &MainComponent::deviceManager>;
template struct Reach<Message, &juce::AlertWindow::textLayout>;
template struct Reach<FieldNames, &juce::AlertWindow::textboxNames>;
template struct Reach<BoxNames, &juce::AlertWindow::comboBoxNames>;

int failures = 0;

bool check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
    return ok;
}

void pump (int ms) { juce::MessageManager::getInstance()->runDispatchLoopUntil (ms); }

template <class Condition>
bool waitFor (Condition condition, int ms)
{
    for (int waited = 0; waited < ms; waited += 20)
    {
        if (condition()) return true;
        pump (20);
    }
    return condition();
}

// The window's callback, with a look at what it gives the device before that is muted.
struct Listener : juce::AudioIODeviceCallback
{
    explicit Listener (MainComponent& w) : window (w) {}
    void audioDeviceAboutToStart (juce::AudioIODevice* d) override { window.io.audioDeviceAboutToStart (d); }
    void audioDeviceStopped() override { window.io.audioDeviceStopped(); }
    void audioDeviceIOCallbackWithContext (const float* const* in, int numIn, float* const* out, int numOut, int n, const juce::AudioIODeviceCallbackContext&) override
    {
        window.io.deviceBlock (in, numIn, out, numOut, n);
        for (int c = 0; c < numOut; ++c)
            if (out[c] != nullptr)
            {
                const auto range = juce::FloatVectorOperations::findMinAndMax (out[c], n);
                peak = std::max ({ peak.load(), -range.getStart(), range.getEnd() });
                juce::FloatVectorOperations::clear (out[c], n);
            }
        ++blocks;
    }

    // The loudest sample of the next `ms`; nothing when the device did not call.
    std::optional<float> peakOver (int ms)
    {
        blocks = 0;
        peak = 0.0f;
        pump (ms);
        return blocks > 0 ? std::optional<float> (peak.load()) : std::nullopt;
    }

    MainComponent& window;
    std::atomic<int> blocks { 0 };
    std::atomic<float> peak { 0.0f };
};

// ---- the keyboard ---------------------------------------------------------------------------------------------------------------
struct Played { int pitch, velocity; double at; };   // `at`: milliseconds

juce::String notesText (const std::vector<Played>& notes)
{
    juce::StringArray list;
    for (const auto& n : notes) list.add (juce::MidiMessage::getMidiNoteName (n.pitch, true, true, 4) + " at " + juce::String (n.velocity));
    return list.joinIntoString (", ");
}

void keyboard (MainComponent& w, Listener& mix)
{
    std::printf ("a MIDI keyboard connected after the start:\n");
    auto& manager = w.*reach (Manager());
    const juce::String name = "Olympus proof keyboard " + juce::String::toHexString (juce::Random::getSystemRandom().nextInt());
    const auto listed = [&]
    {
        for (const auto& d : juce::MidiInput::getAvailableDevices())
            if (d.name.contains (name)) return d.identifier;
        return juce::String();
    };

    w.addMidiTrack();
    juce::String error;
    const int track = (int) w.session.tracks.size() - 1;
    if (! check (track >= 0 && w.session.setTrackArm (track, true, error), "a MIDI track is there and armed " + error)) return;
    check (listed().isEmpty(), "the port is not there while the window starts");

    std::unique_ptr<juce::MidiOutput> port;
    port = juce::MidiOutput::createNewDevice (name);
    const double made = juce::Time::getMillisecondCounterHiRes();
    const bool on = waitFor ([&] { const auto id = listed(); return id.isNotEmpty() && manager.isMidiInputDeviceEnabled (id); }, 5000);
    check (on, juce::String ("the window switches the new port on by itself") + (on ? ", after " + juce::String (juce::roundToInt (juce::Time::getMillisecondCounterHiRes() - made)) + " ms" : port == nullptr ? ": the port could not be made" : listed().isEmpty() ? ": the system does not list it" : ": it is listed and stays off"));
    if (port == nullptr) return;

    const auto send = [&] (int pitch, int velocity)
    {
        port->sendMessageNow (velocity > 0 ? juce::MidiMessage::noteOn (1, pitch, (juce::uint8) velocity) : juce::MidiMessage::noteOff (1, pitch));
    };
    const auto before = mix.peakOver (400);
    check (before && *before == 0.0f, before ? "the mix is silent before the note (peak " + juce::String (*before, 4) + ")" : juce::String ("the device does not call"));
    send (60, 100);
    const auto after = mix.peakOver (400);
    check (after && *after > 0.001f, "a note of the new keyboard is heard in the mix (peak " + juce::String (after.value_or (0.0f), 4) + ")");
    send (60, 0);
    waitFor ([&] { const auto p = mix.peakOver (100); return p && *p == 0.0f; }, 1000);

    const auto inputs = manager.getCurrentAudioDevice()->getActiveInputChannels().countNumberOfSetBits();
    w.toggleRecord();
    if (! check (w.isRecording(), "REC starts with the MIDI track alone armed, on an output with " + juce::String (inputs) + " inputs")) return;
    pump (300);
    std::vector<Played> played { { 60, 100, 0 }, { 64, 71, 0 }, { 67, 33, 0 }, { 60, 127, 0 } };
    for (auto& p : played)
    {
        p.at = juce::Time::getMillisecondCounterHiRes();
        send (p.pitch, p.velocity);
        pump (180);
        send (p.pitch, 0);
        pump (90);
    }
    w.toggleRecord();

    std::vector<Played> kept;
    double worst = 0.0;
    size_t clips = 0;
    bool lengths = true;
    {
        const juce::ScopedLock sl (w.session.lock);
        const auto& found = w.session.tracks[(size_t) track]->midiClips;
        clips = found.size();
        for (const auto& c : found)
            for (const auto& n : c.notes)
            {
                kept.push_back ({ n.pitch, n.velocity, 1000.0 * w.session.tempo.beatsToSamples (n.startBeat) / w.session.sampleRate });
                lengths = lengths && n.durationBeats > 0.0 && n.channel == 1;
            }
    }
    std::sort (kept.begin(), kept.end(), [] (const Played& a, const Played& b) { return a.at < b.at; });
    bool same = clips == 1 && lengths && kept.size() == played.size();
    for (size_t i = 0; same && i < kept.size(); ++i)
    {
        same = kept[i].pitch == played[i].pitch && kept[i].velocity == played[i].velocity;
        worst = std::max (worst, std::abs ((kept[i].at - kept[0].at) - (played[i].at - played[0].at)));
    }
    check (same, "the take is one clip with the notes that were played: " + notesText (played) + (same ? juce::String() : " (it has " + juce::String ((int) clips) + " clips: " + notesText (kept) + ")"));
    if (same) check (worst < 30.0, "each as long after the first as it was played (at most " + juce::String (worst, 1) + " ms off)");
}

// ---- the dialog -------------------------------------------------------------------------------------------------------------------
juce::AlertWindow* dialog() { return dynamic_cast<juce::AlertWindow*> (juce::Component::getCurrentlyModalComponent()); }

void press (juce::AlertWindow& box, const juce::KeyPress& key)
{
    if (auto* peer = box.getPeer()) peer->handleKeyPress (key);
    pump (15);
}
void press (juce::AlertWindow& box, int code) { press (box, juce::KeyPress (code)); }

void type (juce::AlertWindow& box, const juce::String& text)
{
    for (auto c = text.getCharPointer(); ! c.isEmpty(); ++c) press (box, juce::KeyPress ((int) *c, {}, *c));
}

void click (juce::AlertWindow& box, const juce::Component* on)
{
    auto* peer = box.getPeer();
    if (peer == nullptr || on == nullptr) return;
    const auto at = box.getLocalPoint (on, on->getLocalBounds().getCentre()).toFloat();
    for (const auto mods : { juce::ModifierKeys(), juce::ModifierKeys (juce::ModifierKeys::leftButtonModifier), juce::ModifierKeys() })
        peer->handleMouseEvent (juce::MouseInputSource::InputSourceType::mouse, at, mods, juce::MouseInputSource::defaultPressure, juce::MouseInputSource::defaultOrientation, juce::Time::currentTimeMillis());
    pump (100);
}

// Whether the open dialog is on the screen with all its text: what each text needs beside what it has. Nothing, or what is wrong.
juce::String misfits (juce::AlertWindow& box)
{
    juce::StringArray wrong;
    const auto area = box.getLocalBounds();
    auto& lf = box.getLookAndFeel();
    const auto widthOf = [] (const juce::Font& f, const juce::String& s) { return juce::GlyphArrangement::getStringWidth (f, s); };
    const auto needs = [&] (const juce::String& what, float needed, float has) { if (needed > has) wrong.add ("'" + what + "' needs " + juce::String (needed, 1) + " px and has " + juce::String (has, 1)); };

    auto* window = [(NSView*) box.getWindowHandle() window];
    const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect (box.getScreenBounds());
    if (! box.isShowing() || window == nil || ! [window isVisible] || display == nullptr || ! display->userBounds.contains (box.getScreenBounds().toFloat()))
        wrong.add ("the dialog is not whole on the screen: " + box.getScreenBounds().toString());

    std::vector<std::pair<juce::String, const juce::Component*>> fields;
    for (const auto* n : { "have", "missing" }) fields.push_back ({ (box.*reach (FieldNames()))[(int) fields.size()], box.getTextEditor (n) });
    for (const auto* n : { "complete", "licensed" }) fields.push_back ({ (box.*reach (BoxNames()))[(int) fields.size() - 2], box.getComboBoxComponent (n) });
    constexpr int kLabelHeight = 14, kMessageTop = 30;   // where the box draws a field's name (over the field) and its message
    int above = kMessageTop;
    const auto& message = box.*reach (Message());
    needs ("the message, across", message.getWidth(), (float) area.getWidth());
    above += (int) std::ceil (message.getHeight());
    for (const auto& [label, field] : fields)
    {
        if (field == nullptr || label.isEmpty()) { wrong.add ("a field or its name is missing"); continue; }
        if (! area.contains (field->getBounds())) wrong.add ("the field '" + label + "' is outside the dialog");
        if (field->getY() - kLabelHeight < above) wrong.add ("'" + label + "' is drawn over what is above it, by " + juce::String (above - field->getY() + kLabelHeight) + " px");
        needs (label, widthOf (lf.getAlertWindowFont(), label), (float) field->getWidth());
        needs (label + ", in height", lf.getAlertWindowFont().getHeight(), (float) kLabelHeight);
        above = field->getBottom();
        if (const auto* combo = dynamic_cast<const juce::ComboBox*> (field))
            for (auto* child : combo->getChildren())
                if (const auto* shown = dynamic_cast<const juce::Label*> (child))
                    for (int i = 0; i < combo->getNumItems(); ++i)   // the others are shown when they are chosen
                        needs (combo->getItemText (i), widthOf (shown->getFont(), combo->getItemText (i)), (float) shown->getBorderSize().subtractedFrom (shown->getLocalBounds()).getWidth());
    }
    if (box.getNumButtons() != 2) wrong.add ("it has " + juce::String (box.getNumButtons()) + " buttons");
    for (int i = 0; i < box.getNumButtons(); ++i)
    {
        auto& b = dynamic_cast<juce::TextButton&> (*box.getButton (i));
        if (! area.contains (b.getBounds())) wrong.add ("the button " + b.getButtonText() + " is outside the dialog");
        if (b.getY() < above) wrong.add ("the button " + b.getButtonText() + " is over a field");
        needs (b.getButtonText(), widthOf (lf.getTextButtonFont (b, b.getHeight()), b.getButtonText()), (float) b.getWidth() - 8.0f);
    }
    return wrong.joinIntoString ("; ");
}

void soundsDialog (MainComponent& w, const juce::File& settings, const juce::File& picture)
{
    std::printf ("the real Sounds I have dialog:\n");
    const juce::String plugin = "Test Gain";
    const auto open = [&] (const juce::String& of) -> juce::AlertWindow*
    {
        if (! check (dialog() == nullptr && ! w.isDialogOpen(), "no dialog is open")) return nullptr;
        w.openSoundsDialog (of);
        pump (300);
        auto* box = dialog();
        if (! check (box != nullptr && w.isDialogOpen(), "it opens for " + of)) return nullptr;
        // This program is not the application in front, so another's window may lie over the dialog, and a covered window takes no click.
        auto* window = [(NSView*) box->getWindowHandle() window];
        [window setLevel: NSStatusWindowLevel];
        [window orderFrontRegardless];
        pump (100);
        const auto wrong = misfits (*box);
        check (wrong.isEmpty(), "it is on the screen, whole, and cuts no text" + (wrong.isEmpty() ? " (" + juce::String (box->getWidth()) + " x " + juce::String (box->getHeight()) + ")" : ": " + wrong));
        return box;
    };
    const auto closed = [&] { return waitFor ([&] { return dialog() == nullptr && ! w.isDialogOpen(); }, 2000); };
    const auto kept = [&]
    {
        const auto now = Settings::load (settings);
        const auto* e = library::find (now.libraries, plugin);
        return e == nullptr ? juce::String ("nothing")
                            : "have " + e->have.joinIntoString ("+") + ", not " + e->missing.joinIntoString ("+") + (e->complete ? ", all" : ", maybe more") + (now.unlicensedPlugins.contains (plugin) ? ", not licensed" : ", licensed");
    };

    // OK with the mouse, every field filled in with the keyboard alone
    auto* box = open (plugin);
    if (box == nullptr) return;
    click (*box, box->getTextEditor ("have"));
    type (*box, "Jazz, Studio");
    press (*box, juce::KeyPress::tabKey);
    type (*box, "Upright");
    press (*box, juce::KeyPress::tabKey);
    press (*box, juce::KeyPress::downKey);
    press (*box, juce::KeyPress::tabKey);
    press (*box, juce::KeyPress::downKey);
    pump (200);
    const auto wrong = misfits (*box);
    check (wrong.isEmpty(), "filled in, it still cuts no text" + (wrong.isEmpty() ? juce::String() : ": " + wrong));
    if (picture != juce::File())
    {
        picture.deleteFile();
        juce::FileOutputStream out (picture);
        check (out.openedOk() && juce::PNGImageFormat().writeImageToStream (box->createComponentSnapshot (box->getLocalBounds(), false, 2.0f), out), "its picture is in " + picture.getFullPathName());
    }
    click (*box, box->getButton ("OK"));
    check (closed(), "a click on OK closes it");
    check (kept() == "have Jazz+Studio, not Upright, all, not licensed", "and what was typed is stored: " + kept());

    const auto refuses = [&] (const juce::String& how, const std::function<void (juce::AlertWindow&)>& answer)
    {
        const auto before = settings.loadFileAsString();
        auto* b = open (plugin);
        if (b == nullptr) return;
        check (b->getTextEditorContents ("have") == "Jazz, Studio" && b->getTextEditorContents ("missing") == "Upright"
                   && b->getComboBoxComponent ("complete")->getSelectedItemIndex() == 1 && b->getComboBoxComponent ("licensed")->getSelectedItemIndex() == 1, "it shows what was stored");
        click (*b, b->getTextEditor ("have"));
        type (*b, "Other");
        const bool typed = b->getTextEditorContents ("have") == "Other";
        answer (*b);
        check (closed() && typed && settings.loadFileAsString() == before, how + " closes it and changes nothing" + (typed ? "" : " (nothing was typed)"));
    };
    refuses ("Cancel", [] (auto& b) { click (b, b.getButton ("Cancel")); });
    refuses ("Escape", [] (auto& b) { press (b, juce::KeyPress::escapeKey); });

    if (box = open (plugin); box == nullptr) return;
    click (*box, box->getTextEditor ("have"));
    type (*box, "Rock");
    press (*box, juce::KeyPress::returnKey);
    check (closed() && kept() == "have Rock, not Upright, all, not licensed", "Return is OK: " + kept());

    // once more, for a plugin whose name is as long as names get
    if (box = open ("A Plugin With Quite A Long Name For Its Orchestral Percussion"); box == nullptr) return;
    click (*box, box->getButton ("Cancel"));
    check (closed(), "and it closes again");
}

// The rate the default output runs at now, and its name.
std::pair<juce::String, double> defaultOutput()
{
    const std::unique_ptr<juce::AudioIODeviceType> type (juce::AudioIODeviceType::createAudioIODeviceType_CoreAudio());
    if (type == nullptr) return {};
    type->scanForDevices();
    const auto name = type->getDeviceNames (false)[type->getDefaultDeviceIndex (false)];
    const std::unique_ptr<juce::AudioIODevice> device (name.isEmpty() ? nullptr : type->createDevice (name, {}));
    return device == nullptr ? std::pair<juce::String, double>() : std::pair { name, device->getCurrentSampleRate() };
}

int run (const juce::File& work, const juce::File& picture)
{
    const auto output = defaultOutput();
    if (output.first.isEmpty()) { std::printf ("no audio output on this machine\n"); return 77; }
    if (juce::MidiOutput::createNewDevice ("Olympus trial port") == nullptr) { std::printf ("a virtual MIDI port cannot be made on this machine\n"); return 77; }

    juce::StringArray errors;
    const auto settings = work.getChildFile ("settings.xml");
    MainComponent::Options options;
    options.audioDevice = true;
    options.scanPlugins = false;
    options.includeSystemPlugins = false;
    options.settingsFile = settings;
    options.recordings = work.getChildFile ("takes");
    options.fillCatalog = [] (Catalog& catalog) { test::addTestPlugins (catalog); };
    MainComponent w (options);
    auto& manager = w.*reach (Manager());
    Listener mix (w);
    manager.removeAudioCallback (&w.io);
    manager.addAudioCallback (&mix);
    w.arrange.headlessDialogs = true;
    w.reportError = [&] (const juce::String& m) { errors.add (m); };
    w.notify = [] (const juce::String&) {};
    w.askUnsaved = [] (const juce::String&) { return MainComponent::Unsaved::discard; };
    w.setSize (MainComponent::kDesignWidth, MainComponent::kDesignHeight);
    w.setTopLeftPosition (-6000, 200);   // off the screen: only the dialog is shown
    w.addToDesktop (juce::ComponentPeer::windowIsTemporary);
    w.setVisible (true);
    pump (500);

    int code = 0;
    if (auto* device = manager.getCurrentAudioDevice(); device == nullptr || ! device->isPlaying())
    {
        std::printf ("the audio output %s does not start\n", output.first.toRawUTF8());
        code = 77;
    }
    else
    {
        keyboard (w, mix);
        soundsDialog (w, settings, picture);
        if (auto* left = dialog()) { left->exitModalState (0); pump (200); }
        check (errors.isEmpty(), "the window reported no error" + (errors.isEmpty() ? juce::String() : ": " + errors.joinIntoString (" | ")));
        check (defaultOutput() == output, output.first + " still runs at " + juce::String (output.second, 0) + " Hz");
    }
    manager.removeAudioCallback (&mix);   // before the window goes: it calls the window
    return code;
}
}

int main (int argc, char** argv)
{
    std::setvbuf (stdout, nullptr, _IONBF, 0);
    if (argc < 2)
    {
        std::printf ("usage: CFFIXED_USER_HOME=<work folder> OlympusWindowProbe <work folder> [<picture.png>]\n");
        return 2;
    }
    const juce::File work (juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[1])));
    const auto resolved = [] (const juce::File& f)   // the system leaves /private out of some paths
    {
        char path[PATH_MAX];
        return juce::String::fromUTF8 (::realpath (f.getFullPathName().toRawUTF8(), path) != nullptr ? path : "");
    };
    if (const auto home = juce::File::getSpecialLocation (juce::File::userHomeDirectory); resolved (work).isEmpty() || resolved (home) != resolved (work))
    {
        std::printf ("the home folder must be the work folder, or the log would go to the user's: %s\n", home.getFullPathName().toRawUTF8());
        return 2;
    }
    if (NSDictionary* login = [(NSDictionary*) CGSessionCopyCurrentDictionary() autorelease];
        login == nil || [NSScreen mainScreen] == nil || [login[@"CGSSessionScreenIsLocked"] boolValue] || ! [login[(NSString*) kCGSessionOnConsoleKey] boolValue])
    {
        std::printf ("no window session: nobody is logged in to the screen, or it is locked\n");
        return 77;
    }
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy: NSApplicationActivationPolicyAccessory];   // no icon in the Dock, and the application in front stays there
    int code;
    {
        juce::ScopedJuceInitialiser_GUI gui;
        code = run (work, argc > 2 ? juce::File::getCurrentWorkingDirectory().getChildFile (juce::String::fromUTF8 (argv[2])) : juce::File());
    }
    if (code != 0) return code;
    std::printf (failures == 0 ? "a keyboard connected after the start is heard and recorded, and the Sounds I have dialog fits its text and answers OK and Cancel\n"
                               : "%d of the checks above FAILED\n", failures);
    return failures == 0 ? 0 : 1;
}
