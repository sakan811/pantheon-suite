# Hand-off: the checks GitHub requires on `main`

One step is left, and only the repository's owner can take it: change the list of required checks. Until then `scripts/merge.sh` refuses to merge anything, and the pull request that brought this page cannot land.

## Why

Fifteen test jobs were all called `linux`. GitHub took the first ones to report as the answer for all of them, so a pull request could land before the tests of the plugin it changed had started (#111 landed with three workflows still deciding whether to run; it changed no plugin). Each job now has its own name, `linux (<module>)`, and GitHub has to be told to wait for each.

Two more gaps were closed on the same branch and need nothing from you:

- **A crashed `changes` job no longer passes.** That job decides whether a module's tests are needed. When it failed, the tests were skipped, and GitHub counts a skipped job as passed. Now the tests run.
- **Olympus' tests run when `shared/dsp` changes.** Olympus uses it, but its workflow looked at `shared/ui` only.

## The step

On GitHub: Settings → Branches → the rule for `main` → *Require status checks to pass before merging*. Remove `linux`, then require these 20:

- `linux (…)` for `aegis`, `aether`, `apollo`, `atlas`, `castor`, `dionysus`, `echo`, `hera`, `hermes`, `hestia`, `iris`, `nemesis`, `olympus`, `orpheus` and `selene`
- `dsp-tests`, `linux-plugin-compile`, `analyze`, `facts` and `review`

The page's search finds a check only after it has run once, so open the pull request first. `scripts/facts.sh checks` prints the same list from the workflows; if the two ever differ, believe the script.

Or, in a clone with this change checked out, with `jq` installed and `gh` signed in as the owner, replace the whole list in one go:

```bash
scripts/facts.sh checks | jq -Rn '{strict:false,checks:[inputs|{context:.,app_id:15368}]}' \
  | gh api -X PATCH repos/sakan811/pantheon-suite/branches/main/protection/required_status_checks --input -
```

(`15368` is GitHub Actions, so no other app can report these checks. `strict:false` keeps today's setting.)

## Check it

This prints nothing when GitHub requires exactly the right list; `<` is missing on GitHub, `>` is there but no longer exists:

```bash
diff <(scripts/facts.sh checks | sort) \
  <(gh api repos/sakan811/pantheon-suite/branches/main --jq '.protection.required_status_checks.contexts[]' | sort)
```

## Afterwards

- The pull request can land: `scripts/merge.sh <number> rebase`, or *Enable auto-merge* on its page.
- Any other open pull request stays blocked until it has taken in the new `main`, because its jobs still have the old name.
- To go back, require `dsp-tests`, `linux-plugin-compile`, `analyze` and `linux` again, and revert the change to the workflows.
- When the check above prints nothing, delete the item in [STATUS.md](STATUS.md) and cut this page down to `The step` and `Check it`: a new plugin needs its check added in the same way.
