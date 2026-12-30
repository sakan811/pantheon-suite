---
name: work-the-list
description: Work through docs/TODO.md without being asked between items (take the next item, do it, prove it, tick it, commit it, take the next) for as long as it takes. Use when asked to continue with the to-do list, do the open items, work on your own, or run long or overnight.
argument-hint: "[id|area|kind ...]"
---

What is to be done and where it stands is in `docs/TODO.md` alone: a session that is compacted, stopped or replaced goes on from what it says. So write there first, then act. (Only whether a run is on, and whose, is this clone's: `.git/todo-run.json`. A new session takes a run over with step 1.) Asking for this skill is asking to commit each finished item on its own topic branch; pushing and merging stay the user's to ask for (skill `land`).

1. `scripts/todo.py run [id|area|kind ...]` with what the user named (nothing: the whole list). From now on the Stop hook gives you the next item when you end a turn too soon. It lets you wait for background agents, and it ends the run when nothing is left or nothing moves. It takes any background task for one you wait for, so stop a server or a log tail of yours before you end a turn.
2. `scripts/todo.py next`. An item in hand comes first: read its note, `git log origin/main..` and `git status`, and go on from there. None: go to step 7.
3. A branch for its topic from an up-to-date `main` (`docs/agents.md`, Branches), then `scripts/todo.py start <id> "<proof>"`. The proof is the check that will show the whole item done; it may be one you are about to write. An item too big for one sitting is split into `work` items first. What your other branches finished or set aside is not given out again here, once it is committed there.
4. Do it by its chain (skill `agent-routing`): contract, tests seen to fail, change, review by an agent that did not write it. `scripts/todo.py note <id> "where it stands, and the next step"` after each step that would be lost, and before each agent you wait for.
5. Run the checks as you work with `scripts/build.sh`. When they pass and the review is clean, `scripts/todo.py prove <id>`: it runs the proof and ticks. Two failures of `prove` set the item aside for the user, so do not use it to try things out.
6. Commit the item with its tick, or the list alone if it was set aside, before you change branch (skill `land`, stage A; `scripts/todo.py clear` when `check` asks for it). What you found and did not do is a new item (`add`), which other branches see when this one lands. Then step 2.
7. Report: each item done with its proof and commit; each set aside (`scripts/todo.py list`, `Waits:`; `now` for those on other branches) with the one question it needs answered; what was not checked.

**Set aside, never guess:** `scripts/todo.py park <id> "<the question>"` for a decision, an approval gate of the root CLAUDE.md, a device or ears, then take the next item. Do not stop the run to ask while other items can go on.

**Never** tick by hand, use `again` without the user's word, weaken a proof to pass, or work on something that is not an item.
