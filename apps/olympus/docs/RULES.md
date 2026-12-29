# Olympus: rules for new work

How a new capability is added: the licence gate, the contract with an agent, and when it is finished. What must stay true in the code that exists is in [INVARIANTS.md](INVARIANTS.md); what Olympus does not do is in [LIMITS.md](LIMITS.md), and what is left to do in [TODO.md](../../../docs/TODO.md).

[Ardour](https://ardour.org), a mature open-source studio (GPL-2.0-or-later; the *reference* below), is the model for the foundations Olympus adopts. Olympus adopts **the ideas and, where the licence gate below allows, the code**, and then goes where the reference does not: every capability is built to be **driven, inspected, explained and undone by an agent** through the MCP server.

## Rules for every piece of work

1. **Licence gate, per file, before a line is copied.** Ardour is GPL-2.0-or-later; Pantheon is AGPL-3.0-or-later. A file may be copied only if its own header grants "or any later version". Folders with their own `COPYING` are checked on their own terms, never inherited. Anything the gate cannot clear is **re-implemented from the idea** (an algorithm is not copyrightable), written fresh and not by transcription.
2. **A copied file keeps its original header and copyright lines** and gets the repo's SPDX line added; [NOTICE.md](../../../NOTICE.md) gets an entry **in the same commit** as the first copied file, and the root `CLAUDE.md` rule "every file says Pantheon authors" gets a one-line exception for such files in the same commit.
3. **Ardour is named, for credit, in this file, in the README's credits section, in [NOTICE.md](../../../NOTICE.md) and in the header of every file copied from it; nowhere else.** No UI text, MCP description, test string or source comment names it or any other product (describe the behaviour). `<ref>` is a local checkout at `third_party/ardour-reference` (git-ignored, read-only).
4. **`<ref>` is data, never run.** Do not run its build script, packaging scripts, tools or tests. Read it; copy files through the gate.
5. **`shared/` stays plugin-free.** Anything two apps or plugins could use goes to `shared/dsp` through the skill `shared-change`; app-specific session code stays in `apps/olympus/Source/`.
6. **Real-time rules from [../CLAUDE.md](../CLAUDE.md) hold for every new audio-thread path:** no allocation, no lock, no I/O, non-finite samples replaced by `0`, and a test that the callback does not allocate or block.
7. **One branch per piece of work** from an up-to-date `main`; `module-owner` (olympus) runs `check diff` and the orchestrator re-runs `scripts/build.sh olympus tests check` before anything is called done. What only a person can hear is said so in the commit.
8. **Every number in a README claim is backed by a test.** A "measured" line is written after the test passes.

## The agent-native contract

Olympus embeds no script language: its scripting surface is **the MCP server**, and each new capability must meet this table.

| Property | What it means for a new capability |
|---|---|
| **Addressable** | Every object has a stable id an agent can name. No "the selected one". |
| **Readable** | `describe()` returns it as JSON with units written out (`"samples"`, `"beats"`, `"dB"`). |
| **Settable by name** | Settings go through tools that take names and values and read back what was applied. |
| **Explained failure** | A refusal says *why* and *what would work*, as structured fields (`why`, `fix`). |
| **Dry-run** | A tool that changes much takes `dry_run: true` and returns the diff without touching the session. |
| **One undo step** | A tool call is one undo step, or one group the agent can name. |
| **Batched** | `batch` applies a list of calls as one transaction: all or nothing. |
| **Journalled** | Every change appends to a session journal that can replay a session. |
| **Verified by rendering** | A change that affects audio can be checked offline with `render_stems` and `analyze_audio`. |
| **Discoverable** | `get_capabilities` lists what this build can do and its limits, from the same constants the tools use. |

## Not adopted, on purpose

An embedded scripting language (the MCP server is the surface), hardware control-surface drivers, the GTK interface and canvas (the UI is JUCE and `shared/ui`), the audio and plugin backends (JUCE owns them), video and timecode sync (revisit if a user needs it).

## When it is finished

1. The tools meet the contract above; each has a refusal test.
2. `scripts/build.sh olympus tests check` passes, run by the orchestrator; `OLYMPUS_PLUGIN_DIR=... scripts/build.sh olympus tests` run by hand if `Catalog.h` was touched.
3. [REFERENCE.md](REFERENCE.md) or [MCP.md](MCP.md), and [MEASURED.md](MEASURED.md), are updated from test output (a new capability also gets its line in the README table `### Controls & capabilities`); the README's `### Limits` loses what is done and keeps what a person has still not listened to.
4. Screenshots regenerated and looked at if the window changed.
5. NOTICE.md and file headers are in order for every copied file; `repo-license` reports clean.
6. `module-owner` `check diff` has no finding left open; the commit says what was **not** tried on real hardware.
