# CRUD audit: can every thing a user makes be created, seen, changed and deleted safely?

For all 16 plugins, both apps and `shared/ui`: first done at `fda11f5` (findings 1 to 44), done again at `03ae0c2` (45 to 65) and at `1ba7146` (66 onwards). It is a backlog: delete a line when it is fixed (the numbers
stay), and this file when it is empty.

**P** = reproduced by a throwaway check; **V** = the cited code was opened and shows the fault, nothing was run; **R** = reported only. Line numbers are those of `1ba7146`.

The third pass read Echo and Aether, `shared/ui`'s preset, undo and A/B code, Olympus' piano roll, its take placement (`Record.h`) and its snapshots, and the parts of the editors of Aegis, Castor, Dionysus, Hera,
Nemesis, Hestia, Atlas, Harmonia and Selene that write settings. It did not read in full: Olympus' mixer, arrangement and six listening tools, and Orpheus' note display.

## 1. Loses the user's work

1 to 10, 45, 46, 63 and 66 are fixed: nothing is left here.

## 2. Wrong sound or wrong data

12 to 31, 47 to 52, 61, 62, 64, 67 and 68 are fixed; 11 was wrong (see the last section), and Atlas has no switch of the kind 50 names.

## 3. Undo, and what is shown

32 to 44, 53, 54, 65, 69 and 70 are fixed.

## 4. Missing operations

55 is done.

- **56. Olympus, window:** a MIDI clip cannot be split, copied, cut or duplicated from its menu. "Split at playhead" says that no clip is there, and Duplicate leaves the MIDI clips of a mixed
  selection out without a word. `duplicate_clip` on the server takes both kinds. (V)
- **57. Olympus:** a track cannot be duplicated, in the window or on the server. (V)
- **58. Olympus, server:** `list_presets` and `load_preset` know the factory presets only, not those the user saved in a plugin of the suite; snap, metronome, track arm and input, and the monitor chain have no tool. (V)
- **59. User presets:** Harmonia and Themis have none, because they have no factory presets and no preset box. (V)
- **60. Duplicate band** is in Hephaestus, but not in Apollo or Iris. (V)
- **71. Olympus, piano roll:** notes can be copied, pasted, duplicated and deleted, but not cut (Cmd+X does nothing there), and the points of the controller lane can be neither selected nor copied: one at a time only. (V)

What the Olympus window lacks of its server's tools is in [its roadmap](../apps/olympus/docs/ROADMAP.md) (`### Window controls missing for shipped tools`).

## Checked and found in order

Saving, renaming and deleting a user preset, with its questions, its file gone and its folder not writable; undo of a reference in Apollo and Iris; Hermes' reference across sessions; the state
round trip of every plugin. Olympus: every saved clip field is read back, removing a track renumbers sends, sidechains and scenes, and undo covers the session. A loaded session does clear the
undo history (JUCE's `replaceState` does it). A session that lacks a parameter opens with its default, also in an instance already in use: 11 said otherwise.
