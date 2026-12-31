# Harmonia: rules that keep it correct (full text)

Moved out of `CLAUDE.md`, which keeps one line per rule. Read the full rule before editing the code it names.

**The engine has no JUCE in it** and is C++17 (the plug-in layer is JUCE; the tools in `Tests/` compile `Source/dsp` alone). Keep it that way: `dsp_test` and `tune_wav` are how every change is measured.

**The latency is fixed and reported.** `AutoTuneEngine::latencySamples()` is `ceil (0.046 x fs)`: the pitch track is known that long before the audio is re-synthesised. The processor tells the host in `prepareToPlay`; it does not change with a setting. BYPASS
(`mix` 0) is the input delayed by that latency, not the input as it is, so the original stays aligned (`selftest`: "bypass = input delayed by reported latency"). Do not make bypass a pass-through.

**One analysis hop is `fs / 250` samples (at least 32), 4 ms.** The corrector, the key tracker and the display's history all run per hop; `hopRateHz()` is what the editor draws against. The history is a power-of-two ring (`kHistory` = 1024) read by the UI thread with `historyAt (index & (kHistory - 1))`.

**The output depends on the input only.** Not on the block size, and `reset()` brings a clean state (dsp_test 7d). The key tracker is deliberately **not** part of `reset()`: the key survives the host jumping around. The host's `reset()` only sets a flag; the engine is reset on the audio thread
in `processBlock`.

**An inf or a NaN in the input is silence** (dsp_test 9): one of them stays in the detector's filters or the corrector's smoothing for good, and the voice would never come back in tune. Do not take that check out of the input path.

**Formants stay because the grains are re-spaced, not resampled.** PSOLA keeps each grain's spectral envelope; Formant 0 is exactly that, and any other value is the only thing that moves the colour. Unvoiced sound (consonants, breath) passes through untouched.

**The note mask is the single truth for "which notes".** `HarmoniaProcessor::currentNoteMask()`: the custom note switches when Scale is Custom, else the scale of the key; with Auto key on, the key being followed (the parameters stay as they were and come back when it is switched off).
The editor's keyboard, the engine and the notes all read it; do not rebuild a mask elsewhere. While a MIDI note is held (`heldMask`, kept by `followMidi` on the audio thread, cleared by a host reset and by `prepareToPlay`) `currentNoteMask()` is the held notes' pitch classes; `keyboardNoteMask()` is what the keys, key and scale say without MIDI, and is what the keyboard buttons and the notes' advice read. The plug-in accepts MIDI (`NEEDS_MIDI_INPUT TRUE`) and stays an effect (`AU_MAIN_TYPE kAudioUnitType_Effect`: do not change it, a different type is a different plug-in to a host).

**Undo and A/B.** `ab` (`ui::AbCompare`) leaves the host's bypass out; the editor's own parameter writes (`setNotes`, `toggleNote`, the style buttons, a detected key) call `ui::beginUndoStep` first so each is one step. The editor's size is kept as `uiScale` in the state (read at the top of the constructor: `setResizeLimits` resizes the window and `resized()` writes the property).

**Presets leave the song alone.** `programs` (`ui::Programs`, [Presets.h](../Source/Presets.h)) has one factory preset, Default, and the user's own. `harmonia::keepsParameter` names what no preset sets or resets: the key, the scale, the note switches, Auto key, the tuning and the bypass. `ab` keeps only the bypass: two keys can be compared. The STYLE buttons set three knobs and are not presets. (`HarmoniaDevTool selftest`.)

**Key detection is a handshake.** The editor (message thread, the only writer) says what it wants (`learnWanted`) and bumps `learnSequence`; `processBlock` acts once per change, on the last wish, so a start and a stop between two blocks cannot cancel or reorder, and a stop with nothing started does nothing; it publishes a result only if about a second of confident singing was heard (`learnedAmount() >= 150`); the editor takes it once with `takeKeyResult`. Listening starts in `processBlock`, so with a host that is not running audio nothing starts: the editor waits a second after Detect, says the host is not running audio and withdraws the request (`blocksRun()` counts the blocks). Nothing here blocks or allocates.

**A fast Speed steps once.** Below `kHoldsBelowMs` (`PitchCorrector.h`) a voice that waits for the Note Hold stays on the held note, not on the sung pitch, wholly and never part-way, which is between two notes. The hop the median lags is made up as well, less and less towards 10 ms. From 10 ms up both are off and the voice is left as sung while it waits (dsp_test 7d4).

**LEAP HOLD is opt-in and Off by default.** It keeps the Note Hold in full for a jump of a semitone or less from the held note and shrinks it between a semitone and a whole tone (`kLeapStartCents`, `kLeapCents`, `kLeapMinFraction` in `PitchCorrector.h`; a design choice, see the README's `### Limits`). A one-semitone step must behave exactly as with it Off. With it Off and Speed at 10 ms or more the corrector must stay bit-identical to the one before it existed: check any change to the hold path against that (dsp_test 7d3 pins the on/off numbers; compare the per-hop output with `leapHold` left at its default).

**Voice range follows the tuning.** `VoiceRange` limits are for A4 = 440 Hz and move with the Tuning knob (`setVoiceRange (index, refA4)`); each top sits a whole tone above the usual top note so that note still tracks with a wide vibrato (dsp_test 7b4). A detection more than an octave away from where the voice just was is a glitch and
passes unless it persists.

**Real time.** `AutoTuneEngine::process` allocates and locks nothing; everything is sized in `prepare()`. The editor reads atomics and the history ring only.

**Parameters.** `ids::`, `note0` ... `note11`; never reorder the choice lists (key names, `kScales`). All are `ParameterID` version 1 except `leap` (LEAP HOLD), which is version 2. `bypass` is the host's bypass parameter (`getBypassParameter()`).
