#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# The one way an agent merges a pull request into main: it arms auto-merge, so GitHub lands it when the required checks pass.
#
#   scripts/merge.sh <number> [rebase|squash|merge]   arm auto-merge (default: rebase)
#   scripts/merge.sh <number> off                     turn auto-merge off
#
# An admin's token can merge past red checks, so this refuses (exit 1, with the reason) unless the pull request is this clone's own branch,
# holds the newest main, has no failed check (required or not), has every CI check required on main and is the only one armed: two that pass apart can break main together. It
# merges directly only when GitHub has nothing left to wait for and every check has finished. A refusal turns auto-merge off again when the pull
# request is ours. scripts/hooks/guard.py refuses the other ways an agent would ordinarily type.
set -uo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/.." || exit 1
n="${1:-}"; method="${2:-rebase}"
[[ "$n" =~ ^[0-9]+$ && "$method" =~ ^(rebase|squash|merge|off)$ ]] || { sed -n '7,8p' "${BASH_SOURCE[0]}" | sed 's/^# *//'; exit 2; }
api="repos/{owner}/{repo}"; ours=false; armed=none; merged=false
disarm() { gh api -X DELETE "$api/pulls/$n/ccr/auto_merge" >/dev/null 2>&1 || gh pr merge "$n" --disable-auto >/dev/null 2>&1; load && [ "$armed" = none ]; }
no()
{
    echo "not merged: $*" >&2
    if [ "$ours" = true ] && [ "$armed" != none ]; then ours=false; disarm && echo "auto-merge turned off" >&2; fi
    [ "$merged" != true ] || { echo "but GitHub had already merged #$n" >&2; exit 1; }
    [ "$armed" = none ] || echo "auto-merge is STILL ON for #$n: scripts/merge.sh $n off" >&2
    exit 1
}
view() { gh api "$api/pulls/$n" --jq '[.state, .merged, .draft, .base.ref, .head.ref, .head.sha, (.head.repo.full_name == .base.repo.full_name), .mergeable_state, (.auto_merge.merge_method // "none"), .rebaseable] | map(tostring) | join(" ")'; }
load() { local v; v=$(view) || no "cannot read pull request $n"; read -r state merged draft base head sha own mergeable armed rebaseable <<< "$v"; }

load
[ "$merged" = true ] && { echo "merged: #$n"; exit 0; }
if [ "$method" = off ]; then
    [ "$armed" = none ] || disarm || { echo "auto-merge is still on for #$n" >&2; exit 1; }
    echo "off: #$n"; exit 0
fi

[ "$state" = open ] && [ "$draft" = false ] || no "#$n is $state, draft: $draft"
[ "$base" = main ] || no "#$n goes into $base, not main"
[ "$own" = true ] || no "#$n comes from a fork"
[ "$(git rev-parse -q --verify "refs/heads/$head")" = "$sha" ] || no "the local branch $head is not at the pull request's head $sha"
ours=true; want=$sha # every check below is of this commit, so nothing else may be armed or merged
same() { [ "$sha" = "$want" ] || no "$head moved to $sha while this ran: run it again"; }
[ "$method" != rebase ] || [ "$rebaseable" != false ] || no "GitHub cannot rebase $head (a conflict was resolved in a merge commit): use the method merge"
git fetch -q origin main || no "cannot fetch main"
git merge-base --is-ancestor FETCH_HEAD "$sha" || no "$head lacks the newest main: merge origin/main into it and run the checks again"
others=$(gh api "$api/pulls?state=open&base=main&per_page=100" --paginate --jq ".[] | select(.auto_merge != null and .number != $n) | .number") || no "cannot list the open pull requests"
[ -z "$others" ] || no "already armed: $(echo $others). One at a time: let it land, then take the new main"
checks() { gh api "$api/commits/$sha/check-runs?per_page=100" --paginate --jq '.check_runs[] | [.status, (.conclusion // "none"), .name] | @tsv'; }
runs=$(checks) || no "cannot read the checks"
bad=$(awk -F'\t' '$1 == "completed" && $2 !~ /^(success|skipped|neutral)$/ { print $3 }' <<< "$runs" | sort -u | tr '\n' ' ')
[ -z "$bad" ] || no "failed: $bad"
required=$(gh api "$api/branches/main" --jq '.protection.required_status_checks.contexts[]') && [ -n "$required" ] || no "cannot read the required checks"
all=$(scripts/facts.sh checks "$sha") && [ -n "$all" ] || no "cannot list the CI checks of $sha"
loose=$(grep -vxFf <(echo "$required") <<< "$all" | paste -sd, -)
[ -z "$loose" ] || no "main does not require: $loose. GitHub would not wait for them; the owner adds them in the branch protection"
finished() # every required check has run, and no check is running or failed
{
    local c
    runs=$(checks) || no "cannot read the checks"
    while IFS= read -r c; do awk -F'\t' -v c="$c" '$3 == c { f = 1 } END { exit !f }' <<< "$runs" || no "the required check $c has not run"; done <<< "$required"
    bad=$(awk -F'\t' '$1 != "completed" || $2 !~ /^(success|skipped|neutral)$/ { print $3 }' <<< "$runs" | sort -u | tr '\n' ' ')
    [ -z "$bad" ] || no "not finished or failed: $bad"
}

if [ "$armed" != "$method" ] && ! why=$(gh api -X PUT "$api/pulls/$n/ccr/auto_merge" -f merge_method="$method" 2>&1); then
    load; [ "$merged" = true ] || same
    if [ "$merged" = false ] && [ "$mergeable" = clean ]; then
        # nothing to wait for, so GitHub has no use for auto-merge: check that this is so, then merge exactly this commit
        finished
        gh api -X PUT "$api/pulls/$n/merge" -f merge_method="$method" -f sha="$want" >/dev/null || no "GitHub refused the merge"
    elif [ "$merged" = false ] && grep -q 'HTTP 404' <<< "$why"; then
        # outside a cloud session the route above does not exist, and gh can do it; but unless GitHub blocks the merge, gh merges on the spot
        [ "$mergeable" = blocked ] || finished
        gh pr merge "$n" --auto "--$method" --match-head-commit "$want" >/dev/null || no "GitHub refused auto-merge"
    elif [ "$merged" = false ]; then
        no "GitHub refused auto-merge ($mergeable): $why"
    fi
fi
load
if [ "$merged" = true ]; then echo "merged: #$n"
elif same && [ "$armed" = "$method" ]; then echo "armed: #$n lands by $method when its required checks pass"
else no "auto-merge is not on ($armed, $mergeable)"; fi
