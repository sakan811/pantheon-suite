# The checks GitHub requires on `main`

Only the repository's owner changes this list. A new plugin's workflow adds a check, `linux (<module>)`, and `scripts/merge.sh` refuses every merge until GitHub requires it too.

## The step

On GitHub: Settings → Branches → the rule for `main` → *Require status checks to pass before merging*. Require these:

- `linux (…)` for `aegis`, `aether`, `apollo`, `atlas`, `castor`, `dionysus`, `echo`, `harmonia`, `hephaestus`, `hera`, `hermes`, `hestia`, `iris`, `nemesis`, `olympus`, `orpheus` and `selene`
- `dsp-tests`, `linux-plugin-compile`, `analyze`, `facts` and `review`

The page's search finds a check only after it has run once, so open the pull request that adds it first. `scripts/facts.sh checks` prints the same list from the workflows; if the two ever differ, believe the script.

Or, in a clone with this change checked out, with `jq` installed and `gh` signed in as the owner, replace the whole list in one go:

```bash
scripts/facts.sh checks | jq -Rn '{strict:false,checks:[inputs|{context:.,app_id:15368}]}' \
  | gh api -X PATCH repos/sakan811/pantheon-suite/branches/main/protection/required_status_checks --input -
```

(`15368` is GitHub Actions, so no other app can report these checks. `strict:false` does not ask a branch to hold the newest `main`; `scripts/merge.sh` does.)

## Check it

This prints nothing when GitHub requires exactly the right list; `<` is missing on GitHub, `>` is there but no longer exists:

```bash
diff <(scripts/facts.sh checks | sort) \
  <(gh api repos/sakan811/pantheon-suite/branches/main --jq '.protection.required_status_checks.contexts[]' | sort)
```
