# CLAUDE.md

Olympus Studio: a JUCE standalone app (macOS, builds on Linux for CI) that holds a timeline of clips on tracks (with a tempo map, markers, a loop and undo), a chain of plugins on each track, and writes the stems out; plus an MCP server over the same session so an agent can place the chains. See [README.md](README.md) for what it does, and [../../CLAUDE.md](../../CLAUDE.md) (`## Layout and dependency direction`) for the runtime-only plugin hosting, `suiteNames()`, and `scanSuiteOnly` rules.

## Build and verify

Build, test and snapshot commands live in [README.md](README.md) (`## Build & develop`); shared defaults and `scripts/build.sh` live in [../../CLAUDE.md](../../CLAUDE.md) (`## Building and checking`, `## Module conventions & defaults`).

- `OlympusMcp` is the MCP server target; `OLYMPUS_PLUGIN_DIR=$PWD/plugins/hermes/build scripts/build.sh olympus tests` runs the real plugin hosting check (run it by hand after touching `Catalog.h`).
- `OlympusTests` and `OlympusUiCheck` need no built plugin and no audio device: plugins are `test::GainPlugin` (`Tests/TestPlugin.h`, a gain with two presets and an optional latency).
- `UiCheck` runs headless with no display: it replaces `makeEditorWindow` so no native window is opened (a native window under a bare X server aborts the process).
- There is no listening test: how it sounds is checked by a person. What a program can try on a real machine is in [scripts/proofs/](../../scripts/proofs) (each file's header says what), run by hand or by `scripts/todo.py prove`: `olympus-device` plays on the real output devices (`Tests/DeviceProbe.cpp`), `olympus-window` connects a MIDI keyboard after the start and answers the real Sounds I have dialog (`Tests/WindowProbe.mm`), `suite-daw` works the plugins' own windows as a DAW shows them (`Tests/DawProbe.mm`), `olympus-au-preset` and `olympus-ducking` use the server, and `olympus-dawproject` imports a folder of someone's `.dawproject` songs (`olympus-dawproject-made` checks it with songs it makes). Say in the commit which of them ran.

## Layout

`scripts/map.sh olympus` lists every file with its purpose (`scripts/map.sh olympus Session` only some); `scripts/map.sh find <name> olympus` says where something is defined. By folder:

```
Source/Session.h, Session/   the session: what it holds (SessionTypes.h), one .cpp per topic (Playback, Render, ProjectRead, ...)
Source/Edit.h, Edit/         Editor: every timeline edit and its undo, one .cpp per topic
Source/Mcp.h, Mcp/           the MCP server; a tool's schema is in ToolList.cpp, what it does in the .cpp of its topic
                             (Checks.cpp: check_stems, check_midi and the evidence, on shared/mcp)
Source/UI/                   the window (MainComponent*.cpp), the arrangement (Arrange*.cpp), the piano roll (PianoRoll*.cpp), mixer
Source/Analyze.h, Analyze/   the mixing and mastering analysis, one header per topic
Source/*.h                   one job each: scan, tempo, transport, recording, export, imports
Tests/Cases/, Tests/*Tests.h the session's checks (OlympusTests); Tests/Window/ the window's (OlympusUiCheck)
```

`OlympusTests <part of a group's name>` and `OlympusUiCheck <section number>` run one group, most in under a second; run both whole before finishing.

## Invariants (titles only; **read the full bullet in [docs/INVARIANTS.md](docs/INVARIANTS.md) before editing the code it names**: search it for the title)

- One Session, three users
- All tracks render together, block by block
- Parallel tracks keep the serial bytes, and only the first parts run beside each other
- A stem is aligned with its audio
- Stems are 32-bit float by default
- The message thread never waits for `Session::lock` while a render runs. Paint and `notes()` read the monitor latency with a try-lock (`monitorLatencyMs`, the value kept while busy), never `Session::monitorLatency`
- A project never loses what it cannot use
- The undo history is bounded by memory as well as by count
- Plugin states are read before `Session::lock` is taken
- A plugin with a profile is set up before its state is applied
- The project format is versioned
- The server writes only what it is told to
- The monitor chain is playback only, never in a render, not in the project, saved in `monitor.xml`
- MIDI input has two FIFOs, and only the piano roll's preview shares the message thread's
- A take captures hardware notes and controllers, and before the try-lock
- A MIDI-only REC is valid: no file, but a take
- An armed MIDI track plays its live input while the transport is stopped, and only its live input
- Recording is real-time safe, its files are written by a thread, and a take lands minus the latency
- One audio path, the device's
- Takes name device inputs by their absolute number; the callback passes only the switched-on ones
- A take starts where the playhead was at its first block
- Punch trims a take at the stop, needs layers, and starts two bars early
- Loop recording is decided at REC and fixed for the take
- Each pass of a loop take is a take, from `loopPasses`, and the last pass plays
- The MIDI of a loop take is paired in arrival order
- Comping copies a range of a take, and a take is promoted by its layer
- Take lanes are the view of the takes, and a sub-lane's part that plays is lit
- Input monitoring is the device's input, through the track's chain, and it is never in a render
- The count-in is click only, and holds the position
- Plugins are created and edited on the message thread
- A start that died is not repeated
- Nothing is destroyed under `Session::lock`
- A plugin's latency change is followed on the window's timer
- LampButton exists only because shared/ui's look-and-feel lights every switch in one 
- Every timeline edit goes through `Editor`
- Polarity is at the source, before the chain, in every path
- A group's VCA offset is added to the fader and to a volume lane, in every path
- Links reach the members of an active group; `alone` reaches the track only
- Colour, polarity and group are structure, undone by XML snapshots
- Every start, stop and locate is a ramp decided by `Transport.h`
- The audio callback has its own copy of the transport
- Every plugin is stereo, or it is refused
- Quit, NEW and OPEN wait while a render runs or a dialog is open
- Quit, NEW and OPEN with changes stop a running take first
- Autosave never changes the project
- The clipboard lives in the Editor, is not undoable state and is not in the project
- Adding, removing, moving, or bypassing a track or a plugin (or replacing/copying a chain) is undoable
- Playlists: the playing clips live in `Track::clips`, the others in `Track::playlists`, and every whole-session walk visits both
- Mixer scenes follow the tracks by index
- A moved track keeps its place in the sums
- A duplicated track is read from its own project XML
- Solo-isolate joins after the walk upstream; solo-safe guards the solo flag
- A slot's insert point is a flag, not a place in the chain
- The piano roll holds a clip by its identity, not by its number
- A muted MIDI clip gives no event to any path
- An edit ends the notes it takes away while they sound
- A mute point is a second audibility flag
- Clips are samples at the session's rate, and the session's rate is the device's
- A stretched clip plays a rendered buffer, and every position is in it
- Beat locks
- The arrangement's snapshot asks no plugin anything, and a missed lock block is made good in the next one
- Opening a project keeps the window answering, and logs each plugin's time
- The master applies to the mix only
- An external save of the open project file is noticed on the timer
- CLIP is latched per project: NEW and OPEN clear it
- The device's output is held at full scale; the master's peak is read before that
- Audio Units are hosted on macOS only (JUCE_PLUGINHOST_AU, set under if(APPLE)): the 
- The scan reads plugins on the message thread and blocks it while it runs; a plugin that 
- Overriding lanes are not played, in any path
- A pass is one undo step
- The plugin listener only sets atomics
- Region effects render from the original, never from the last render, and loading never runs a plugin
- A track's stereo width is applied once, before the fader, in every path
- A limit has one number, and `get_capabilities` reports that number
- A batch is one structural undo step, and a refused call puts everything back
- A snapshot is the project XML in the server's memory, and a restore is one structural undo step
- The server's own state is journalled, and a call that changes the session can be tried first
- An import names what it leaves out, and writes audio before the session
- Controllers play with the notes and are a plain list
- The server's MIDI tools call the Editor's operators and add nothing of their own to the notes
- What the user has of a plugin's sounds is what they said, and the settings file owns it
- The listening tools change nothing and play fresh copies
- A plugin is heard in place through `Slot::tap`, which only an offline render sets
- An export renders the mix once as float and works on the result
- The writer does nothing while a render runs

## New work, and the limits

- [docs/REFERENCE.md](docs/REFERENCE.md): what each control and capability does, by topic; search it for the title. Like the README, every claim in it is backed by a test.
- [docs/MCP.md](docs/MCP.md): the MCP server's tools, batches, snapshots, journal and refusals; search it for the tool. Every claim is backed by a test.
- [docs/MEASURED.md](docs/MEASURED.md): what each test group proves; search it for `[n]`. A line is written after its test passes.
- [docs/RULES.md](docs/RULES.md): the licence gate, the contract each new tool meets, when work is finished. Read it before adding a capability.
- [docs/LIMITS.md](docs/LIMITS.md): what must not be described as done. Read it before writing a README or doc claim.
