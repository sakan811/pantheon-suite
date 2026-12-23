# CRUD audit: can every thing a user makes be created, seen, changed and deleted safely?

Done on `main` at `fda11f5` for all 14 plugins, both apps and `shared/ui`. It is a backlog: delete a line when it is fixed (the numbers stay), and this file when it is empty.

By reading the code only: **nothing was built or run to reproduce these**, except two Themis items (marked). **V** = the cited code was opened a second time and shows the
fault; **R** = reported by one reader, not checked again. Line numbers are those of `fda11f5`.

## 1. Loses the user's work

Nothing open: 1 to 10 are fixed.

## 2. Wrong sound or wrong data

Nothing open: 12 to 31 are fixed.

## 3. Undo, and what is shown

32 to 44 are fixed. Found since:
- **Olympus:** dragging a marker, the `M` key and the older actions of the clip menu wait for the session lock during a render, so the window stands still until it ends (R); the tempo field, the
  time signature box and the marker menu refuse with a message instead (`ArrangeView::refusedByRender`).
- **Olympus:** moving a MIDI clip or deleting its notes while it plays can leave a note sounding until the next stop or seek; muting and deleting the clip do not (`Session::releaseClipLocked`). (R)

## 4. Missing operations

- **Olympus:** a MIDI clip cannot be split, and the clip menu's Duplicate takes audio clips only (`duplicate_clip` takes both). (R)
- **User presets:** Harmonia and Themis have none, because they have no factory presets and no preset box. (R)

## 5. Missing tests

Nothing open.

## Checked and found in order

Olympus: every saved clip field is read back, removing a track renumbers sends, sidechains and scenes, and undo covers the session. Hera, Aegis, Selene, Hestia, Dionysus and Harmonia have
no fault of their own beyond the shared ones above. A loaded session does clear the undo history (JUCE's `replaceState` does it), which several readers doubted. A session that lacks a
parameter opens with its default, also in an instance already in use: finding 11 said otherwise, and a check in Aegis' `UiCheck` showed that it was wrong.
