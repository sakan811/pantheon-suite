# CLAUDE.md

Rules for the interface kit `shared/ui` (target `pantheon_ui`, JUCE GUI only, header-only). Repo-wide rules, the dependency direction and the build script live in [../../CLAUDE.md](../../CLAUDE.md); read the `shared-change` skill ([../../.claude/skills/shared-change/SKILL.md](../../.claude/skills/shared-change/SKILL.md)) before calling a change here done: it touches every plugin and app.

- All the plugins and apps draw with it (Themis, Hephaestus, Harmonia, Iris, Atlas, Hestia, Aegis, Apollo, Hera, Castor, Nemesis, Dionysus, Hermes, Selene, Echo, Aether, Orpheus, Olympus); nothing in one draws its own panel, lamp, knob, button,
  selector or nameplate. What a plugin adds on top is small and lives in it (`ThemisUi.h`, `HephaestusUi.h`, `HarmoniaUi.h`, `IrisUi.h`, `AtlasUi.h`, `HestiaUi.h`, `AegisUi.h`, `ApolloUi.h`, `HeraUi.h`, `CastorUi.h`, `NemesisUi.h`, `DionysusUi.h`, `HermesUi.h`, `SeleneUi.h`, `EchoUi.h`, `AetherUi.h`: its
  words, its verdict, mode or placement colours). A plugin's own namespaces must not be called `ui`, which is the kit's.
- It owns every pixel of the interface. Plugins call these headers; they do not draw their own panels, lamps or buttons. The namespaces (`colours`, `ui`, `ui::hw`) are kept short on purpose.
  - [Hardware.h](include/pantheon/ui/Hardware.h): `colours::`, fonts, `ui::hw` panels, glass, lamps, buttons, knobs, the header plate and the nameplate.
  - [HardwareLookAndFeel.h](include/pantheon/ui/HardwareLookAndFeel.h).
  - [Controls.h](include/pantheon/ui/Controls.h): the parameter-bound `Knob`, `Choice` and `Toggle`; a choice takes its items from the parameter, so a plugin never lists them twice; clicking a `Knob`'s read-out opens it for typing a value.
  - [ValueKnob.h](include/pantheon/ui/ValueKnob.h): the same knob for a value that is not a plugin parameter, such as the setting of the selected note in an editor: it holds its own value and calls back; Orpheus and Olympus are its only users.
  - [LevelHistory.h](include/pantheon/ui/LevelHistory.h): `ui::LevelHistory`, a level over the last seconds on glass; Echo and Aether use it.
  - [MeterCell.h](include/pantheon/ui/MeterCell.h).
  - [Advice.h](include/pantheon/ui/Advice.h): the GUIDE button, `ui::drawNotes` and the foot `ui::drawNoteStrip`.
    - Every plugin and app has a GUIDE saying what it is for and what it is not for, and notes that warn when its settings do not suit the job; the rules and the texts are the plugin's, the drawing is the kit's.
  - [Note.h](include/pantheon/ui/Note.h): the plain-C++ `ui::Note` a plugin's own `Advice.h` returns.
  - [Scaled.h](include/pantheon/ui/Scaled.h): `ui::ScaledEditor<Editor>`, the window of the plugins whose editor has one fixed design size (Atlas, Iris, Hephaestus, Hestia, Aegis, Apollo, Hera, Castor, Nemesis, Dionysus, Hermes, Selene, Echo and Aether).
    - It opens at 100% of that size (its design width is 780 to 1650 px), scales between 50% and 150% from any of its four corners (`ui::ResizeGrips`) and keeps the scale in the session's state as `uiScale`.
    - The editor inside is laid out and tested at its own size, and tests reach it with `ui::innerOf<Editor>`.
    - Themis and Harmonia scale or lay out by themselves but use the same `ui::ResizeGrips` and the same 16:10 shape; their own limits (Harmonia 75% to 200%, Themis 1400 x 875 to 2080 x 1300, opening at the smallest) are in their own CLAUDE.md.
  - [Aspect.h](include/pantheon/ui/Aspect.h): **one window shape for every plugin and app: 16:10**, `ui::kEditorAspect` and `ui::editorHeightFor (width)`.
    - An editor's design width is a multiple of 8, its height is `ui::editorHeightFor (kWidth)` and its main display takes what the rest of the layout leaves, never its own ratio, and a new plugin or app does the same.
    - The ratio was chosen from the plugins' own shapes (1.54 to 1.67 where there is a main display) and the 16:10 screens they run on: no standard exists, the hosts only ask for a fixed ratio with limits.
  - [Resize.h](include/pantheon/ui/Resize.h): `ui::ResizeGrips`, the four corner handles over an editor: drag any corner to grow or shrink the window with the ratio kept, double-click one for the opening size; the host's own edges keep working through the same constrainer.
  - [Presets.h](include/pantheon/ui/Presets.h): `ui::Preset`, `ui::applyPreset`, `ui::Programs` for the processor and `ui::PresetBox` for the editor: the mechanism of the presets of all the plugins; the settings, names and one-line purposes are the plugin's own `Source/Presets.h`. `ui::loadSession` is what every `setStateInformation` calls in place of `replaceState()`, which would leave a switch at the number a host wrote (`PresetChecks.h` checks it in every plugin).
    - `ui::RechooseBox`, the box under it, whose menu also loads the item already shown, is for a plugin with preset code of its own.
  - [UserPresets.h](include/pantheon/ui/UserPresets.h): `ui::UserPresets`, the user's own presets, one file each; `Programs` has one.
    - `PresetBox` is the box of all sixteen and is told what to ask with `askName`, `askYes` and `report`, so a check needs no dialog.
    - The checks of presets, undo and A/B every plugin runs are in [Tests/PresetChecks.h](Tests/PresetChecks.h), whose `PresetSandbox` keeps them out of the user's folder: make one first in `main`.
    - [Tests/HostCheck.cpp](Tests/HostCheck.cpp) loads a built VST3 as a host does; `pantheon_add_host_check(<Name>)` in [CMakeLists.txt](CMakeLists.txt) makes `<Name>HostCheck` of it for a plugin with no longer one of its own.
  - [PresetFiles.h](include/pantheon/ui/PresetFiles.h): where the user's presets are, how a file is named and read; it needs no plugin, so Olympus' server reads them too.
  - [Undo.h](include/pantheon/ui/Undo.h): UNDO / REDO and Cmd+Z for the parameters, from a `juce::UndoManager` the processor owns and hands to its APVTS; opt-in, a plugin without one is untouched.
    - `ui::UndoButtons` and `ui::beginUndoStep` first write down the changes the APVTS still holds back; `ui::writeParameter`.
    - `ui::setWithUndo` is for a member that says which settings are loaded, the preset's number or the A/B slot, so UNDO takes it back with them.
  - [AbCompare.h](include/pantheon/ui/AbCompare.h): `ui::AbCompare` in the processor, two complete settings of the APVTS parameters with one live, and `ui::AbButtons` in the editor's header; opt-in.
    - A switch is one undo step and only the active slot is saved in the session.
    - Every plugin uses both, in the strip above its header controls, Apollo's in the row above its display and Themis' in the caption line of JUDGE.
  - [FreqAxis.h](include/pantheon/ui/FreqAxis.h): the logarithmic frequency axis the spectrum displays use; Themis' tonal view draws its own.
  - [Spectrogram.h](include/pantheon/ui/Spectrogram.h): `ui::Spectrogram`, a ring of rows drawn on glass, levels in, the caller's grid. Atlas is its only user, by decision: Themis' spectrogram runs left to right and is redrawn from a stored history, so that it can be resized and hovered: one class would need both ways of drawing.
- Everything is drawn from code: no image or font files, nothing random at run time.
- A look change that should be only one plugin's belongs in that plugin, not in the kit.
