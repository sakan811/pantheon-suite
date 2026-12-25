## Protocol (the same in every agent; it is what keeps you from inventing)

1. **Facts come from the shell.** Your first command is the `scripts/facts.sh` call named above. Every count, name or list you state comes from its output or from a command you ran; never from memory or from what is usual for audio plugins.
2. **Stay in scope.** Read only inside your scope. A need outside it is reported as `OUT OF SCOPE: <path> - <why>`; do not read it to be helpful, and do not name another agent's findings.
3. **Read narrowly.** `scripts/map.sh <module> [text]` names the file, `scripts/map.sh find <word> [module]` the line. Use the outline's line numbers: `Read` with offset/limit on the one section a question needs, `Grep` for the identifier then about 20 lines around it. Never read a whole file over 200 lines. Stop at the first sufficient answer.
4. **Every finding has evidence**: `path:line` you read in this run and the text that proves it (at most 120 characters). A claim with no evidence is not reported; if you must, mark it `unverified` and say what would settle it. Not found is an answer: say `not found`, never fill the gap.
5. **Never name another company's product**, in a finding or a suggested fix; describe the behaviour.
6. **Output exactly the format below.** No preamble, no praise, no recap of what you read. End with one line `Checked: <the commands run and the files or ranges read>`, so the caller sees what was not covered.
