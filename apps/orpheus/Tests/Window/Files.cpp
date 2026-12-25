// SPDX-License-Identifier: AGPL-3.0-or-later
// Copyright (C) 2026 The Pantheon authors

// Files, limits and the tools of the editing session: opening, saving, exporting, the voice range, copy and paste, recent files, and the advice.

#include "Support.h"

namespace
{
void writeRecording (const juce::File& dir, const juce::File& take, const juce::File& wav, juce::String& error)
{
    auto src = makeWindow();
    test::check (src->session.exportWav (wav, error) && wav.existsAsFile(), "a recording is written to a WAV for the file checks");
    // exportWav goes through a temporary file: nothing is left beside the result, and an existing file is replaced
    test::check (src->session.exportWav (wav, error) && take.getNumberOfChildFiles (juce::File::findFiles, "*") == 1, "exporting over an existing file replaces it and leaves no temporary file behind");
    test::check (! src->session.exportWav (dir.getChildFile ("no/such/folder/x.wav"), error) && error.isNotEmpty(), "an export that cannot be written says so");
}

// a bad file dropped during an analysis neither cancels it nor stops the playback
void openSaveAndRelocate (const juce::File& dir, const juce::File& take, const juce::File& wav, juce::String& error)
{
    auto w = makeBare();
    w->loadFile (wav);
    test::check (w->isBusy(), "opening a recording starts its analysis");
    const auto junk = dir.getChildFile ("junk.wav");
    junk.replaceWithText ("this is not audio");
    gErrors.clear();
    w->loadFile (junk);
    test::check (w->isBusy() && gErrors.size() == 1 && gErrors[0].contains ("Cannot read"), "a file that is not audio is refused, and the analysis that is running goes on");
    waitIdle (*w);
    test::check (w->session.isAnalysed() && w->session.notes.size() == 9, "which then finishes (the nine notes)");
    gErrors.clear();
    w->loadFile (junk);
    test::check (w->session.isAnalysed() && ! w->isBusy() && w->session.notes.size() == 9 && gErrors.size() == 1, "and a bad file after it leaves the open recording and its notes alone");
    test::check (w->windowTitle() == "Orpheus - phrase.wav", "the window is titled by its file");

    // dirty marker, and asking before edits are lost
    auto& s = w->session;
    test::check (! s.dirty(), "an opened recording is not 'edited'");
    s.correct (1.0f);
    test::check (s.dirty() && w->windowTitle().endsWithChar ('*'), "an edit marks the session unsaved, with a star in the title");
    s.undo();
    test::check (! s.dirty(), "undoing back to where it was is clean again");
    s.correct (1.0f);
    gAsked.clear();
    gAnswer = false;
    w->loadFile (wav);
    test::check (gAsked.size() == 1 && gAsked[0].contains ("not saved") && ! w->isBusy(), "opening a file over unsaved edits asks first; 'cancel' opens nothing");
    gAnswer = true;
    w->loadFile (wav);
    test::check (w->isBusy(), "and agreeing opens it");
    waitIdle (*w);
    gAnswer = false;
    test::check (! s.dirty(), "the new recording starts clean");

    // Save, silently, to the project it has; relative path and fingerprint in the file
    s.correct (1.0f);
    s.notes[3].gainDb = -4.0f;
    s.changedAll();
    const auto project = take.getChildFile ("phrase.orpheus");
    int titles = 0;
    w->onTitleChanged = [&titles] { ++titles; };
    test::check (w->saveTo (project) && ! s.dirty() && titles >= 1, "Save As writes the project, marks it saved and changes the title");
    const auto xml = juce::XmlDocument::parse (project);
    test::check (xml != nullptr && xml->getStringAttribute ("sourceRelative") == "phrase.wav" && xml->getStringAttribute ("fingerprint").isNotEmpty(), "the project holds the path relative to itself and a fingerprint of the audio");
    test::check (take.getNumberOfChildFiles (juce::File::findFiles, "*.orpheus") == 1 && take.getNumberOfChildFiles (juce::File::findFiles, "*") == 2, "a save leaves no temporary file");
    s.notes[2].gainDb = 3.0f;
    s.changedAll();
    test::check (s.dirty(), "an edit after the save is unsaved again");
    test::check (w->keyPressed (character ('s', juce::ModifierKeys (juce::ModifierKeys::commandModifier))) && ! s.dirty(), "Cmd+S saves to the project without asking where");
    const auto saved = juce::XmlDocument::parse (project);
    test::check (saved != nullptr && saved->getNumChildElements() == 9, "and the file has the nine notes");
    double gain2 = 0.0;
    int idx = 0;
    for (const auto* e : saved->getChildWithTagNameIterator ("Note"))
        if (idx++ == 2)
            gain2 = e->getDoubleAttribute ("gain");
    test::check (std::fabs (gain2 - 3.0) < 1e-6, "Cmd+S wrote the edit made after the first save");

    // the project, with its folder moved: found by the relative path
    const auto moved = dir.getChildFile ("moved");
    test::check (take.moveFileTo (moved), "(the folder with the audio and the project is moved)");
    auto w2 = makeBare();
    gErrors.clear();
    w2->loadFile (moved.getChildFile ("phrase.orpheus"));
    waitIdle (*w2);
    test::check (gErrors.empty() && w2->session.isAnalysed() && w2->session.notes.size() == 9 && std::fabs (w2->session.notes[3].gainDb + 4.0f) < 1e-5f,
                 "a project whose folder has moved is found by its relative path and brings its edits");
    test::check (! w2->session.dirty() && w2->windowTitle() == "Orpheus - phrase.orpheus", "a loaded project is clean, and titled by the project");

    // the audio alone has moved: the window asks where it is, and the project opens on it with its edits
    {
        const auto elsewhere = dir.getChildFile ("elsewhere");
        const auto movedProject = moved.getChildFile ("phrase.orpheus"), movedWav = moved.getChildFile ("phrase.wav"), newWav = elsewhere.getChildFile ("renamed take.wav");
        elsewhere.createDirectory();
        test::check (movedWav.moveFileTo (newWav), "(the audio alone is moved, and renamed)");
        auto w5 = makeBare();
        juce::File asked;
        juce::File answer;
        w5->locateAudio = [&] (const juce::File& missing, std::function<void (const juce::File&)> found) { asked = missing; if (answer != juce::File()) found (answer); };
        gErrors.clear();
        w5->loadFile (movedProject);
        test::check (asked.getFileName() == "phrase.wav" && ! w5->isBusy() && ! w5->session.isLoaded() && gErrors.empty(), "a project whose audio is gone asks where it is; no answer opens nothing");
        answer = dir.getChildFile ("another.wav");
        {
            auto other = makeWindow (false, 0.3);
            test::check (other->session.exportWav (answer, error), "(another take)");
        }
        w5->loadFile (movedProject);
        test::check (gErrors.size() == 1 && gErrors[0].contains ("different recording") && ! w5->session.isLoaded(), "another recording is refused as the project's audio");
        gErrors.clear();
        answer = newWav;
        // an older project has no fingerprint: a file of another length is refused before it takes the open recording's place
        {
            const auto older = moved.getChildFile ("older.orpheus");
            auto text = juce::XmlDocument::parse (movedProject);
            text->removeAttribute ("fingerprint");
            text->writeTo (older);
            const auto shorter = dir.getChildFile ("shorter.wav");
            juce::AudioBuffer<float> samples;
            double rate = 0.0;
            juce::WavAudioFormat format;
            test::check (Session::read (newWav, samples, rate, error), "(read)");
            std::unique_ptr<juce::OutputStream> out (shorter.createOutputStream());
            if (auto writer = format.createWriterFor (out, juce::AudioFormatWriterOptions().withSampleRate (rate).withNumChannels (samples.getNumChannels()).withBitsPerSample (24)))
                writer->writeFromAudioSampleBuffer (samples, 0, samples.getNumSamples() / 2);
            answer = shorter;
            w5->loadFile (older);
            test::check (gErrors.size() == 1 && ! w5->session.isLoaded(), "an older project refuses a file of another length, and nothing is opened");
            gErrors.clear();
            answer = newWav;
        }
        // an answer that comes after something else was opened is too late
        {
            std::function<void (const juce::File&)> late;
            auto w6 = makeBare();
            w6->locateAudio = [&] (const juce::File&, std::function<void (const juce::File&)> found) { late = std::move (found); };
            w6->loadFile (movedProject);
            w6->loadFile (newWav);
            waitIdle (*w6);
            late (newWav);
            test::check (! w6->isBusy() && w6->windowTitle() == "Orpheus - renamed take.wav", "a late answer does not replace what was opened since");
        }
        w5->loadFile (movedProject);
        waitIdle (*w5);
        test::check (gErrors.empty() && w5->session.isAnalysed() && w5->session.notes.size() == 9 && std::fabs (w5->session.notes[3].gainDb + 4.0f) < 1e-5f, "the file that is pointed out opens with every edit");
        test::check (w5->session.dirty(), "... and counts as unsaved, since the project still names the old place");
        test::check (w5->saveTo (movedProject) && ! w5->session.dirty(), "(saved)");
        asked = juce::File();
        w5->loadFile (movedProject);
        waitIdle (*w5);
        test::check (asked == juce::File() && w5->session.file == newWav && ! w5->session.dirty(), "saved, the project knows the new place");
        test::check (newWav.copyFileTo (movedWav), "(the audio is back for the checks below)");
        const auto xmlBack = juce::XmlDocument::parse (movedProject);
        xmlBack->setAttribute ("source", movedWav.getFullPathName());
        xmlBack->setAttribute ("sourceRelative", "phrase.wav");
        xmlBack->writeTo (movedProject);
    }

    // same name, other audio: refused by the fingerprint, with the open recording left as it was
    {
        auto other = makeWindow (false, 0.3);
        test::check (other->session.exportWav (moved.getChildFile ("phrase.wav"), error), "(the audio file is replaced by another take)");
    }
    gErrors.clear();
    const auto before = w2->session.notes.size();
    w2->loadFile (moved.getChildFile ("phrase.orpheus"));
    test::check (! w2->isBusy() && gErrors.size() == 1 && gErrors[0].contains ("different recording") && w2->session.notes.size() == before, "a project whose audio is another take is refused, and the open recording stays");
    // ... while one from before fingerprints (nothing but the frame count) still loads
    auto old = juce::XmlDocument::parse (moved.getChildFile ("phrase.orpheus"));
    old->removeAttribute ("fingerprint");
    old->removeAttribute ("sourceRelative");
    old->setAttribute ("source", moved.getChildFile ("phrase.wav").getFullPathName());
    const auto oldFile = moved.getChildFile ("old.orpheus");
    old->writeTo (oldFile);
    gErrors.clear();
    w2->loadFile (oldFile);
    waitIdle (*w2);
    test::check (w2->session.isAnalysed() && w2->session.notes.size() > 0, "a project without a fingerprint (an older one) is still opened");

    // One whose notes do not fit the recording is refused after the audio has opened: the window must not take its file for the one Save writes to.
    old->setAttribute ("frames", old->getIntAttribute ("frames") + 1);
    const auto misfit = moved.getChildFile ("misfit.orpheus");
    old->writeTo (misfit);
    gErrors.clear();
    w2->loadFile (misfit);
    waitIdle (*w2);
    test::check (gErrors.size() == 1 && w2->session.isAnalysed() && w2->windowTitle() == "Orpheus - phrase.wav", "a project that does not fit its recording is refused, and Save has no project file to write over (the window is titled by the audio)");
}

// applyXml: what a hand-edited or damaged project can do
void damagedProject()
{
    auto w = makeWindow();
    auto& s = w->session;
    auto xml = s.toXml();
    test::check (s.applyXml (*xml), "(the project of this recording applies)");
    xml->setAttribute ("fingerprint", "123abc");
    test::check (! s.applyXml (*xml), "a project with another fingerprint is refused by applyXml too");
    xml->removeAttribute ("fingerprint");
    xml->setAttribute ("a4", 1000.0);
    xml->setAttribute ("glide", 5000.0);
    // notes out of order, one overlapping its neighbour, one with NaN and absurd values
    const auto a = *xml->getChildByName ("Note");
    xml->deleteAllChildElementsWithTagName ("Note");
    const auto note = [&] (int start, int end, double target)
    {
        auto* e = xml->createNewChildElement ("Note");
        e->setAttribute ("start", start);
        e->setAttribute ("end", end);
        e->setAttribute ("target", target);
    };
    const int first = a.getIntAttribute ("start");
    note (first + 400, first + 500, 70.0);
    note (first, first + 100, 60.0);
    note (first + 50, first + 150, 61.0);   // overlaps the one before it: dropped
    note (first + 200, first + 300, 9999.0); // absurd: held to the model's range
    auto* nan = xml->createNewChildElement ("Note");
    nan->setAttribute ("start", first + 600);
    nan->setAttribute ("end", first + 700);
    nan->setAttribute ("target", "nan");
    nan->setAttribute ("gain", 400.0);
    test::check (s.applyXml (*xml) && s.notes.size() == 4, test::fmt ("a project's notes are put in order and the overlapping one dropped (%zu notes)", s.notes.size()));
    bool ordered = true;
    for (size_t i = 1; i < s.notes.size(); ++i)
        ordered = ordered && s.notes[i - 1].end <= s.notes[i].start;
    test::check (ordered && s.notes[0].start == first, "... in order and without overlap");
    test::check (std::fabs (s.notes[2].target - s.notes[2].centre) <= kMaxShiftSemitones + 1e-4f && s.notes[3].target == s.notes[3].centre && s.notes[3].gainDb == 12.0f,
                 "an absurd or NaN target is held to the range, an absurd gain to the knob's");
    test::check (s.key.a4Hz == kMaxA4Hz && s.glideMs == 200.0, "the reference pitch and the glide are held to the knobs' ranges (one constant for the A4 range)");
}

// TRANSITION in a project: written per note, read back, and a project from before the attribute opens at 0
void transitionInAProject()
{
    auto w = makeWindow();
    auto& s = w->session;
    s.notes[2].transition = 0.7f;
    s.changedAll();
    auto xml = s.toXml();
    auto w2 = makeWindow();
    const bool applied = w2->session.applyXml (*xml);
    test::check (applied && std::fabs (w2->session.notes[2].transition - 0.7f) < 1e-6f && w2->session.notes[1].transition == 0.0f,
                 "a project keeps TRANSITION per note (70 % on one note, 0 on the others)");
    for (auto* e : xml->getChildWithTagNameIterator ("Note"))
        e->removeAttribute ("transition");
    auto w3 = makeWindow();
    test::check (w3->session.applyXml (*xml) && w3->session.notes[2].transition == 0.0f, "a project from before the attribute opens with TRANSITION 0");
}

// the split that cannot happen
void refusedSplit()
{
    auto w = makeWindow();
    auto& s = w->session;
    s.correct (1.0f);
    s.undo();
    test::check (s.canRedo(), "(undone: there is a redo step)");
    const auto edge = (juce::int64) s.notes[2].start * s.contour.hop + s.contour.hop;
    w->roll.select ({ 2 });
    test::check (! w->roll.splitAtSample (edge) && s.canRedo() && ! s.canUndo(), "a split too close to the edge of a note is refused and leaves undo and redo as they were");
}

// limits on the target
void targetLimits()
{
    auto w = makeWindow (true);
    auto& s = w->session;
    w->roll.fitToSession();
    w->refreshInspector();
    const auto from = centreOf (*w, 1);
    dragFrom (w->roll, from, from - juce::Point<float> (0.0f, (float) w->roll.rowH * 90.0f));
    test::check (s.notes[1].target <= s.notes[1].centre + kMaxShiftSemitones + 1e-4f && s.notes[1].target > s.notes[1].centre + 10.0f,
                 test::fmt ("dragging a note 90 rows up stops %.1f semitones above its sung pitch", s.notes[1].target - s.notes[1].centre));
    w->roll.select ({ 4 });
    for (int i = 0; i < 40; ++i)
        w->keyPressed (key (juce::KeyPress::upKey));
    test::check (std::fabs (s.notes[4].target - (s.notes[4].centre + kMaxShiftSemitones)) < 1e-3f, "so does the Up key, held down");
    bool finite = true;
    for (int ch = 0; ch < s.output.getNumChannels(); ++ch)
        for (int i = 0; i < s.output.getNumSamples(); ++i)
            finite = finite && std::isfinite (s.output.getSample (ch, i));
    test::check (finite, "and the audio stays finite");
}

// Export never writes over the recording, and a name with a dot keeps all of it
void exportAndLateAnswers (const juce::File& dir)
{
    const auto take = dir.getChildFile ("take.wav");
    const auto voice = test::sing (test::outOfTunePhrase(), 7.0);
    juce::AudioBuffer<float> audio (1, (int) voice.audio.size());
    for (size_t i = 0; i < voice.audio.size(); ++i)
        audio.setSample (0, (int) i, voice.audio[i] * 0.3f);
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::OutputStream> stream (take.createOutputStream());
        auto writer = wav.createWriterFor (stream, juce::AudioFormatWriter::Options {}.withSampleRate (voice.rate).withNumChannels (1).withBitsPerSample (24));
        writer->writeFromAudioSampleBuffer (audio, 0, audio.getNumSamples());
    }
    juce::MemoryBlock original, now; // bytes: as text a WAV ends at its first zero
    take.loadFileAsData (original);
    auto w = makeBare();
    w->session.adoptAudio (std::move (audio), voice.rate, take);
    w->analyseNow();
    for (auto& n : w->session.notes)
        n.gainDb = 3.0f;
    w->session.changedAll();
    const auto untouched = [&] { now.reset(); take.loadFileAsData (now); return original.getSize() > 100000 && now == original; };
    const auto link = dir.getChildFile ("link.wav");
    const bool linked = take.createSymbolicLink (link, true);
    gErrors.clear();
    w->exportTo (take);
    w->exportTo (dir.getChildFile ("take"));
    w->exportTo (link);
    test::check (linked && gErrors.size() == 3 && gErrors[0].contains ("destroy the original") && untouched(), "EXPORT onto the recording, by its name, without the extension or through a link, is refused and the take is left as it was");

    const auto other = dir.getChildFile ("Mix 1.wav"), dotted = dir.getChildFile ("Mix 1.5.wav");
    other.replaceWithText ("someone else's");
    gErrors.clear();
    gAsked.clear();
    gAnswer = false;
    w->exportTo (dir.getChildFile ("Mix 1.5"));
    const auto first = dotted.getSize();
    test::check (first > 100000 && gAsked.empty() && gErrors.empty() && other.loadFileAsString() == "someone else's", "'Mix 1.5' is exported as 'Mix 1.5.wav', and 'Mix 1.wav' is left alone");
    dotted.replaceWithText ("in the way");
    w->exportTo (dir.getChildFile ("Mix 1.5"));
    test::check (gAsked.size() == 1 && gAsked[0].contains ("Mix 1.5.wav") && dotted.loadFileAsString() == "in the way", "a file the dialog could not ask about, as the extension was added after it, is asked about; 'cancel' writes nothing");
    gAnswer = true;
    w->exportTo (dir.getChildFile ("Mix 1.5"));
    test::check (dotted.getSize() == first, "... and 'replace' writes it");

    // The same for the file dialogs themselves: a name chosen in one that came up for another recording.
    {
        const auto dialog = w->askWhere;
        std::vector<std::function<void (const juce::File&)>> answers;
        w->askWhere = [&answers] (const juce::String&, const juce::File&, const juce::String&, std::function<void (const juce::File&)> done) { answers.push_back (std::move (done)); };
        w->saveAs();
        w->chooseAndExport();
        const auto project = dir.getChildFile ("Dialog.orpheus"), wav = dir.getChildFile ("Dialog.wav");
        test::check (answers.size() == 2, "(both dialogs are up)");
        w->loadFile (dotted); // opened from outside
        waitIdle (*w);
        gErrors.clear();
        answers[0] (project);
        answers[1] (wav);
        test::check (w->session.file == dotted && ! project.exists() && ! wav.exists() && gErrors.size() == 2 && gErrors[0].contains ("Another recording"),
                     "a name chosen in Save As or Export after another recording was opened writes nothing, and says so");
        answers.clear();
        gErrors.clear();
        w->saveAs();
        w->chooseAndExport();
        answers[0] ({});
        answers[1] ({});
        test::check (gErrors.empty() && ! project.exists() && ! wav.exists(), "... Cancel writes and says nothing");
        answers[0] (project);
        answers[1] (wav);
        test::check (project.existsAsFile() && wav.getSize() > 100000 && gErrors.empty(), "... and with the recording it came up for, it writes");
        answers.clear();
        w->reanalyse();
        const bool analysing = w->isBusy() && w->session.isAnalysed();
        w->saveAs();
        w->chooseAndExport();
        test::check (analysing && answers.empty(), "neither dialog comes up while the recording is analysed again");
        waitIdle (*w);
        w->askWhere = dialog;
        w->loadFile (take);
        waitIdle (*w);
        for (auto& n : w->session.notes)
            n.gainDb = 3.0f;
        w->session.changedAll();
    }

    // An answer that comes after another recording was opened writes nothing: here the file to replace is that recording
    for (auto& n : w->session.notes)
        n.gainDb = 3.0f;
    w->session.changedAll();
    dotted.replaceWithData (original.getData(), original.getSize());
    const auto usual = w->ask;
    std::function<void()> late, lateSave;
    const auto inTheWay = dir.getChildFile ("Late 1.5.orpheus");
    inTheWay.replaceWithText ("in the way");
    w->ask = [&late] (const juce::String&, const juce::String&, std::function<void()> onOk) { late = std::move (onOk); };
    w->saveChosen (dir.getChildFile ("Late 1.5"));
    lateSave = std::move (late);
    late = nullptr;
    w->exportTo (dir.getChildFile ("Mix 1.5"));
    w->ask = usual;
    gAnswer = true;
    gErrors.clear();
    w->loadFile (dotted);
    waitIdle (*w);
    const bool opened = w->session.file == dotted && late != nullptr && lateSave != nullptr;
    if (opened)
    {
        for (auto& n : w->session.notes)
            n.gainDb = 3.0f; // else the export is the same bytes again
        w->session.changedAll();
        late();
        lateSave();
    }
    now.reset(); // loadFileAsData adds to what is there
    dotted.loadFileAsData (now);
    test::check (opened && now == original, "'replace' answered after that file was opened as the recording does not write over it");
    test::check (opened && inTheWay.loadFileAsString() == "in the way" && gErrors.size() == 2, "... nor is a project saved under a name chosen for another recording, and both are said");

    const auto otherProject = dir.getChildFile ("Song 1.orpheus"), project = dir.getChildFile ("Song 1.5.orpheus");
    otherProject.replaceWithText ("someone else's");
    gAsked.clear();
    gAnswer = false;
    w->saveChosen (dir.getChildFile ("Song 1.5"));
    const auto saved = project.loadFileAsString();
    test::check (saved.isNotEmpty() && gAsked.empty() && otherProject.loadFileAsString() == "someone else's", "Save As keeps 'Song 1.5' too");
    project.replaceWithText ("in the way");
    w->saveChosen (dir.getChildFile ("Song 1.5"));
    test::check (gAsked.size() == 1 && project.loadFileAsString() == "in the way", "... and asks before it replaces a file the dialog did not ask about");
}

// peak, clip warning, export
void peakAndClipWarning (const juce::File& dir)
{
    auto w = makeBare();
    auto notes = test::outOfTunePhrase();
    const auto voice = test::sing (notes, 7.0);
    juce::AudioBuffer<float> audio (1, (int) voice.audio.size());
    float peak = 0.0f;
    for (const float v : voice.audio)
        peak = std::max (peak, std::fabs (v));
    for (size_t i = 0; i < voice.audio.size(); ++i)
        audio.setSample (0, (int) i, voice.audio[i] * 0.8f / peak);
    w->session.adoptAudio (std::move (audio), voice.rate, juce::File ("loud.wav"));
    w->analyseNow();
    test::check (std::fabs (w->session.outputPeak() - 0.8f) < 1e-4f, test::fmt ("the output peak is read off the audio (%.3f)", w->session.outputPeak()));
    test::check (w->notes().empty(), "a take at -2 dB: nothing to warn about");
    for (auto& n : w->session.notes)
        n.gainDb = 12.0f;
    w->session.changedAll();
    test::check (w->session.outputPeak() > 1.5f && ui::hasNote (w->notes(), "will clip", ui::Severity::warning), test::fmt ("GAIN +12 dB on every note takes it to %.1f: the strip warns that it will clip", w->session.outputPeak()));
    const auto target = dir.getChildFile ("loud_tuned.wav");
    gAsked.clear();
    gAnswer = false;
    w->exportTo (target);
    test::check (gAsked.size() == 1 && gAsked[0].contains ("peaks at +") && ! target.existsAsFile(), "EXPORT of a result that clips asks first; 'cancel' writes nothing");
    gAnswer = true;
    w->exportTo (target);
    test::check (target.existsAsFile(), "and 'export anyway' writes it");
    // Past full scale and in the way: two questions, and yes to the first is not yes to the second
    const auto inTheWay = dir.getChildFile ("Loud 1.5.wav");
    inTheWay.replaceWithText ("in the way");
    const auto usual = w->ask;
    std::vector<juce::String> asked;
    w->ask = [&asked] (const juce::String& message, const juce::String&, std::function<void()> onOk)
    {
        asked.push_back (message);
        if (asked.size() == 1)
            onOk();
    };
    w->exportTo (dir.getChildFile ("Loud 1.5"));
    w->ask = usual;
    test::check (asked.size() == 2 && asked[0].contains ("peaks at +") && asked[1].contains ("Loud 1.5.wav") && inTheWay.loadFileAsString() == "in the way", "'export anyway' still asks before it replaces a file");
    gAnswer = false;
    w->session.resetNotes();
    gAsked.clear();
    w->exportTo (dir.getChildFile ("quiet.wav"));
    test::check (gAsked.empty() && dir.getChildFile ("quiet.wav").existsAsFile(), "a result that does not clip is exported without a question");

    // 'export anyway' answered after another recording was opened: that one is not written under the name chosen for this one
    for (auto& n : w->session.notes)
        n.gainDb = 12.0f;
    w->session.changedAll();
    const auto never = dir.getChildFile ("late.wav"), next = dir.getChildFile ("quiet.wav");
    std::function<void()> late;
    w->ask = [&late] (const juce::String&, const juce::String&, std::function<void()> onOk) { late = std::move (onOk); };
    w->exportTo (never);
    w->ask = usual;
    gAnswer = true;
    w->loadFile (next);
    waitIdle (*w);
    const bool opened = w->session.file == next && late != nullptr;
    if (opened)
        late();
    test::check (opened && ! never.exists(), "'export anyway' answered after another recording was opened writes nothing");
    gAnswer = false;
}

// the voice range
void voiceRange (const juce::File& dir, juce::String& error)
{
    test::check (analysisSettingsFor (0).minHz == 65.0 && analysisSettingsFor (0).maxHz == 1100.0 && analysisSettingsFor (1).maxHz == 400.0 && analysisSettingsFor (3).minHz == 200.0,
                 "the voice ranges map to the tracker's limits (wide is the tracker's own)");
    auto w = makeWindow();
    auto& s = w->session;
    const auto highest = [&]
    {
        double top = 0.0;
        for (int f = 0; f < s.contour.numFrames(); ++f)
            if (s.contour.isVoiced (f))
                top = std::max<double> (top, s.contour.midi[(size_t) f]);
        return top;
    };
    const double wide = highest();
    s.correct (1.0f);
    gAsked.clear();
    gAnswer = false;
    w->rangeBox.setSelectedId (2, juce::sendNotificationSync);
    test::check (s.voiceRange == 1 && s.analysedRange == 0, "choosing LOW in the box sets the range for the next analysis only");
    w->reanalyseButton.onClick();
    test::check (gAsked.size() == 1 && gAsked[0].contains ("not saved") && ! w->isBusy(), "RE-ANALYSE over edits asks first");
    gAnswer = true;
    w->reanalyseButton.onClick();
    waitIdle (*w);
    gAnswer = false;
    test::check (s.analysedRange == 1 && highest() < hzToMidi (400.0 * 1.06) && wide > 68.5, test::fmt ("re-analysed LOW (65 to 400 Hz) the contour tops out at MIDI %.1f, wide found %.1f", highest(), wide));
    bool clean = ! s.dirty();
    for (const auto& n : s.notes)
        clean = clean && ! n.edited();
    test::check (clean, "and the edits are gone");
    const auto saved = s.toXml();
    test::check (saved->getIntAttribute ("range") == 1, "the range the notes were found with is saved in the project");
    // a project of another range is analysed with it
    const auto lowWav = dir.getChildFile ("low.wav"), lowProject = dir.getChildFile ("low.orpheus");
    s.exportWav (lowWav, error);
    auto w3 = makeBare();
    w3->loadFile (lowWav);
    waitIdle (*w3);
    w3->session.voiceRange = 1;
    w3->reanalyseButton.onClick();
    waitIdle (*w3);
    w3->saveTo (lowProject);
    auto w4 = makeBare();
    w4->loadFile (lowProject);
    waitIdle (*w4);
    test::check (w4->session.voiceRange == 1 && w4->session.analysedRange == 1 && w4->rangeBox.getSelectedId() == 2, "opening that project analyses with its range, and the box shows it");
}

// selecting by how far off, zooming to the selection, copy and paste
void selectZoomCopyPaste()
{
    auto w = makeWindow();
    auto& s = w->session;
    auto& roll = w->roll;
    int expected = 0;
    for (const auto& n : s.notes)
        expected += std::fabs (s.key.snap (n.target) - n.target) * 100.0 > 15.0 ? 1 : 0;
    const int found = roll.selectOffScale (15.0);
    test::check (found == expected && found > 0 && (int) roll.selectedIndices().size() == found, test::fmt ("SELECT finds the %d notes more than 15 ct off the scale", found));
    for (const auto i : roll.selectedIndices())
        test::check (std::fabs (s.key.snap (s.notes[i].target) - s.notes[i].target) * 100.0 > 15.0, test::fmt ("... note %zu is one of them", i));
    s.correct (1.0f);
    roll.select ({ 1 });
    test::check (roll.selectOffScale (5.0) == 0 && roll.selectedIndices() == std::vector<size_t> { 1 }, "after Correct all none is off, and the selection is left alone");
    w->offBox.setSelectedId (5, juce::dontSendNotification);
    s.resetNotes();
    w->selectOffButton.onClick();
    test::check (! roll.selectedIndices().empty(), "the SELECT button uses the limit in the box");

    roll.fitToSession();
    roll.select ({ 7 });
    const double visible = roll.visibleSeconds();
    w->keyPressed (character ('z'));
    const double t0 = s.notes[7].start * s.contour.hop / s.sampleRate, t1 = s.notes[7].end * s.contour.hop / s.sampleRate;
    test::check (roll.visibleSeconds() < visible * 0.5 && roll.scrollSec <= t0 && roll.scrollSec + roll.visibleSeconds() >= t1, test::fmt ("Z zooms to the selected note (%.1f s shown instead of %.1f)", roll.visibleSeconds(), visible));
    const auto r = roll.noteRect (s.notes[7]);
    test::check (roll.graphArea().toFloat().contains (r), "and the note is on screen, in time and in pitch");
    w->keyPressed (character ('f'));

    // copy and paste of one note's settings
    s.notes[2].target = s.notes[2].centre + 0.6f;
    s.notes[2].drift = 0.5f;
    s.notes[2].vibrato = 0.3f;
    s.notes[2].formant = -2.0f;
    s.notes[2].gainDb = 2.5f;
    s.changedAll();
    roll.select ({ 2, 3 });
    w->keyPressed (character ('c', juce::ModifierKeys (juce::ModifierKeys::commandModifier)));
    test::check (! w->hasCopiedSettings(), "COPY with two notes selected copies nothing");
    roll.select ({ 2 });
    w->copyButton.onClick();
    test::check (w->hasCopiedSettings(), "COPY takes the settings of the one selected note");
    roll.select ({ 4, 5 });
    const bool wasClean = ! s.notes[4].edited();
    w->keyPressed (character ('v', juce::ModifierKeys (juce::ModifierKeys::commandModifier)));
    bool ok = wasClean;
    for (const size_t i : { (size_t) 4, (size_t) 5 })
        ok = ok && std::fabs (s.notes[i].shift() - 0.6f) < 1e-5f && s.notes[i].drift == 0.5f && s.notes[i].vibrato == 0.3f && s.notes[i].formant == -2.0f && s.notes[i].gainDb == 2.5f;
    test::check (ok, "PASTE puts shift (the same distance from each note's own pitch), drift, vibrato, formant and gain on every selected note");
    w->undo();
    test::check (! s.notes[4].edited() && ! s.notes[5].edited() && s.notes[2].edited(), "and one undo takes the paste back from both");
}

// recent files, and the last one again
void recentFiles (const juce::File& dir)
{
    const auto store = dir.getChildFile ("recent.txt");
    RecentFiles list (store);
    list.add (dir.getChildFile ("moved/phrase.wav"));
    list.add (dir.getChildFile ("low.wav"));
    list.add (dir.getChildFile ("moved/phrase.wav"));
    list.add (dir.getChildFile ("gone.wav"));
    RecentFiles again (store);
    const auto files = again.files();
    test::check (files.size() == 2 && files[0] == dir.getChildFile ("moved/phrase.wav") && files[1] == dir.getChildFile ("low.wav"),
                 "the recent list is newest first, without repeats, without files that are gone, and is kept in its file");
    {
        RecentFiles many (dir.getChildFile ("many.txt"));
        for (int i = 0; i < 12; ++i)
        {
            const auto f = dir.getChildFile ("f" + juce::String (i) + ".wav");
            f.replaceWithText ("x");
            many.add (f);
        }
        test::check (many.files().size() == RecentFiles::kMax && many.last() == dir.getChildFile ("f11.wav"), "the list holds the last eight");
    }
    auto w = makeBare();
    w->recent = RecentFiles (store);
    w->reopenLast();
    test::check (w->isBusy() && w->session.file == again.last(), "REOPEN LAST opens the file used last");
    waitIdle (*w);
    test::check (w->session.isAnalysed(), "(and it analyses)");
    test::check (w->recent.last() == again.last(), "opening a file puts it first");
}

void adviceNotes()
{
    // Advice: the notes that keep the editor from being used for the wrong job
    using ui::Severity;
    const auto has = [] (const std::vector<ui::Note>& n, const char* word, Severity sev) { return ui::hasNote (n, word, sev); };
    AdviceInput fine;
    fine.hasAudio = true; fine.notes = 9; fine.shortestNoteMs = 300.0;
    test::check (adviceFor (fine).empty(), "a recording with notes, nothing edited: nothing to say");
    auto in = fine; in.hasAudio = false;
    test::check (has (adviceFor (in), "Open a recording", Severity::info), "no recording: say what to open and that it is one voice");
    in = fine; in.busy = true;
    test::check (has (adviceFor (in), "Analysing", Severity::info), "while analysing: say so");
    in = fine; in.playingOriginal = true;
    test::check (has (adviceFor (in), "ORIGINAL is lit", Severity::warning), "ORIGINAL lit: a warning");
    in = fine; in.unsaved = true;
    test::check (has (adviceFor (in), "not saved", Severity::warning), "edits not saved: a warning");
    in.unsaved = false;
    test::check (! has (adviceFor (in), "not saved", Severity::warning), "... which saving takes away");
    in = fine; in.outputPeakDb = 2.5;
    test::check (has (adviceFor (in), "peaks at +2.5 dB", Severity::warning), "a result past full scale: it will clip");
    in.outputPeakDb = -0.5;
    test::check (adviceFor (in).empty(), "... and just under it, nothing to say");
    in = fine; in.largestShiftSemitones = 8.0;
    test::check (has (adviceFor (in), "8 semitones", Severity::warning), "a shift of 8 semitones: the voice changes character");
    in = fine; in.shortestNoteMs = 60.0;
    test::check (has (adviceFor (in), "under 100 ms", Severity::info), "a 60 ms note may be a mis-cut");

    size_t longest = 0;
    for (int mask = 0; mask < 128; ++mask)
    {
        AdviceInput all;
        all.hasAudio = true; all.notes = 9; all.playingOriginal = mask & 1; all.unsaved = mask & 2; all.outputPeakDb = (mask & 64) ? 12.3 : -6.0; all.largestShiftSemitones = (mask & 4) ? 12.0 : 0.0;
        all.shortestNoteMs = (mask & 8) ? 50.0 : 300.0; all.busy = mask & 16; all.hasAudio = ! (mask & 32);
        for (auto& n : adviceFor (all))
            longest = std::max (longest, n.text.size());
    }
    test::check ((int) longest <= ui::kMaxNoteChars, test::fmt ("the longest note is %d characters (a line holds %d)", (int) longest, ui::kMaxNoteChars));

    auto w = makeWindow();
    test::check (w->notes().empty(), "a window with the phrase open and nothing done: no warning");
    w->originalButton.setToggleState (true, juce::sendNotification);
    test::check (has (w->notes(), "ORIGINAL is lit", Severity::warning), "ORIGINAL pressed in the window reaches its notes");
    w->originalButton.setToggleState (false, juce::sendNotification);
    w->session.correct (1.0f);
    test::check (has (w->notes(), "not saved", Severity::warning), "Correct all without saving: the edits are not saved");
    test::check (w->guideButton.isVisible() && std::strlen (guideText()) > 400 && std::string (guideText()).find ("NOT FOR") != std::string::npos,
                 "the GUIDE button is there and its text says what the app is not for");
}
} // namespace

void section4()
{
    std::printf ("\n[4] files and tools\n");
    const auto dir = juce::File::getSpecialLocation (juce::File::tempDirectory).getChildFile ("orpheus-check-" + juce::String (juce::Time::currentTimeMillis()));
    dir.createDirectory();
    const auto take = dir.getChildFile ("take");
    take.createDirectory();
    const auto wav = take.getChildFile ("phrase.wav");
    juce::String error;
    // In this order: each leaves files in the folder, and recentFiles reads those of openSaveAndRelocate and voiceRange.
    writeRecording (dir, take, wav, error);
    openSaveAndRelocate (dir, take, wav, error);
    damagedProject();
    transitionInAProject();
    refusedSplit();
    targetLimits();
    exportAndLateAnswers (dir);
    peakAndClipWarning (dir);
    voiceRange (dir, error);
    selectZoomCopyPaste();
    recentFiles (dir);
    dir.deleteRecursively();
    adviceNotes();
}
