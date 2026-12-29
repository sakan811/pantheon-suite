# CLAUDE.md

Rules for `shared/mcp` (target `pantheon_mcp`, header-only, namespace `pmcp`): what the MCP servers of the plugins and apps share. Repo-wide rules, the dependency direction and the build script live in [../../CLAUDE.md](../../CLAUDE.md); read the `shared-change` skill ([../../.claude/skills/shared-change/SKILL.md](../../.claude/skills/shared-change/SKILL.md)) before calling a change here done.

An agent cannot hear, and it fills what it does not know with what sounds likely. These servers are made so that a wrong statement is caught before the user reads it.

## The files

- [StemCheck.h](include/pantheon/mcp/StemCheck.h) and [MidiCheck.h](include/pantheon/mcp/MidiCheck.h): the anomaly checks. Plain C++, no JUCE. [Finding.h](include/pantheon/mcp/Finding.h) is what they answer.
- [FileChecks.h](include/pantheon/mcp/FileChecks.h): the same checks as the tools `check_stems` and `check_midi`: files in, JSON out.
- [MidiRead.h](include/pantheon/mcp/MidiRead.h): reads a .mid file and keeps its notes of no length (JUCE puts a tick's note-offs first, so they would hang); Olympus' import uses it too.
- [Harness.h](include/pantheon/mcp/Harness.h): evidence numbers, `check_claims`, `list_evidence`. [Json.h](include/pantheon/mcp/Json.h): schemas, and the refusal of an argument a tool does not have.
- [Protocol.h](include/pantheon/mcp/Protocol.h): JSON-RPC, one message per line. Orpheus and the plugins use it; Olympus has its own (resources, prompts, a journal) and uses the harness and the checks.
- [PluginServer.h](include/pantheon/mcp/PluginServer.h): the 12 tools of a plugin's server, made from the plugin itself: its parameters, presets and GUIDE. `pantheon_add_plugin_mcp` in [CMakeLists.txt](CMakeLists.txt) makes the target `<Name>Mcp`; the plugin's own part is `Source/McpMain.cpp`.
- [PluginSelfTest.h](include/pantheon/mcp/PluginSelfTest.h): `<Name>Mcp --selftest`, run by `scripts/build.sh <name> mcp` and in CI.

## Rules

- **Nothing here knows a plugin.** A plugin hands over its guide and, if it has them, its own readings (`Extras`).
- **An answer is evidence only for what it measured.** Each one gets a number (`E7`). It goes stale when the settings or a file it names change, and a refusal or a dry run gets none.
- **One claim checks one value.** A number in a sentence that no claim of the call checked is named (`numbers_not_checked`) and the call is not `all_confirmed`; a verdict carries `suspected` and `not_looked_for` from the answer it rests on. A digit after a letter ("C4", "x12") is taken for a name and not looked at.
- **A finding says how sure it is.** `suspected` is true when a sound made that way on purpose has the same numbers. Every check, and every render, lists `looked_for` and `not_looked_for`: "nothing found" is worth no more than that list, so a new check is added to it.
- **A refusal changes nothing, and names what would have worked** (the nearest parameter, the choices, the range).
- **A value set is read back.** `set_parameters` answers with what the plugin shows afterwards, and with every other parameter that moved.
- **A check is tested both ways.** [Tests/CheckTests.h](Tests/CheckTests.h) puts one fault into a clean sound or tune: that finding and no other has to come, and none from the clean one. `OlympusTests` [136] runs it.
- **Threads:** the protocol and the renders run on a worker; everything that touches the processor's parameters goes through `onMessageThread`. A render uses a fresh copy of the plugin, never the one that holds the settings.
- **macOS needs `initialiseNSApplication()` before the message loop** (`PluginMain.h`): a console program has no application object, so the loop returned at once and every server hung as it started.
- stdout belongs to the protocol: print nothing else there.
