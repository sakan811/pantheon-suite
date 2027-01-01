# Olympus: what it does not do (do not describe it as done)

What is still to be fixed or checked is in [TODO.md](../../../docs/TODO.md), under olympus.

## Not planned

Say so if asked; build one only when the user asks for it.

- Clips are held whole in memory; nothing streams from disk. Stretching is offline.
- Plugins are edited in their own windows, with no inline panel, and are listed by the FX button, not drawn on the arrangement. A clip's effects have no window: they take a plugin's defaults or the settings of the track's plugins.
- Only the playlist that plays is drawn. A take's sub-lane shows a block, not its waveform, and a comp is not drawn there. Recording again on a track adds another take group.
- The Export dialog has no dither switch, true-peak target or free ranges; the server's `export_mix` has them.
- The journal records what the server is asked, not the window's edits. Some refusals carry the generic `fix`.
- Sessions are imported from DAWproject and `.rpp` only, without their plugins, sends, fades and loops, and with no automation but volume and pan. The DAWproject reader was tried on songs another DAW wrote: every track, note, length and velocity came in, and a recording with warp markers at its own speed. Clips that the markers stretch, automation that names its fader by an id or stands in clips, and tempo and meter changes were added after that and are tested only on files built in the format's shape.
- A frozen track keeps the ducking it was frozen with: a later change to the key's track is heard after a new freeze.

## Checked only by the tests, never by a person

Until its `hand` item in [TODO.md](../../../docs/TODO.md) is ticked, none of this is described as verified: how anything sounds, recording from a real interface or keyboard, native dialogs and drags. The tests use `test::GainPlugin` and a fake device. Real plugins of the suite are hosted by the real-plugin check (`OLYMPUS_PLUGIN_DIR`) and by the proofs in `scripts/proofs/`, one of which plays on the Mac's own output devices.
