#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Copyright (C) 2026 The Pantheon authors
#
# One way to configure, build and check a plugin or app of this repository, as fast as this machine allows.
#
#   scripts/build.sh [-v] [--fast | --universal] <name> [what...]
#
#   <name>   a folder of plugins/ or apps/ (hestia, aegis, orpheus, ...), or `suite`: every one of them, up to three at a time (default: bin)
#   what     check (default)  the DSP tests and the editor check, built together and run
#            tests | ui | snap | host   <Name>Tests, <Name>UiCheck, <Name>Snapshot, <Name>HostCheck (built and run; snap writes docs/screenshot.png;
#                                       Harmonia's editor check is `HarmoniaDevTool selftest`, Themis' is ThemisSmoke; host
#                                       loads the built VST3, so ask for vst3 with it)
#            vst3 | au | app            the plugin formats and the standalone (built, not run)
#            mcp                        the MCP server: a plugin's is built and checks itself (--selftest), an app's is built (its checks test it); then
#                                       scripts/claims.py compares the documents with what the server answers
#            bin                        vst3, au, app and mcp, those that the module has
#            all                        check, host, vst3, au and app, those that the plugin has
#            tests=<group> | ui=<group>  only that group of the check program (olympus ui=42, olympus tests=engine); refused when the
#                                       program takes none, which is read from the file its main is in: it knows "--group", or uses argv[1]
#                                       for more than comparing it with a fixed word
#            anything else              taken as a CMake target name, built (and run if it is a console tool)
#   -v       print everything (so does CI, when the variable CI is set)
#   --fast   without link-time optimisation, in <module>/build-fast, which never installs. Measure DSP speed and install from the full build.
#   --universal   macOS: for both kinds of Mac (arm64 and x86_64), in <module>/build-universal, which never installs. It compiles everything twice.
#
# Without --universal a build is for this machine's processor only. It uses as many compilers at once as the cores and the memory carry.
#
# Without -v it prints what fails: the compiler's errors, its warnings about this repository's files, and of each check program the failing
# lines under their group heading and the summary. The rest is in logs/ of the build folder: build.log and one <Program>.log for each program.
#
# What makes it quick: one `cmake --build` for all the targets asked for (so the cores are shared between them, not used
# one target after another); configure from nothing only when the build folder has no CMakeCache.txt, and again only when a CMakeLists
# changed (a Makefile folder: every time); Ninja for a new build folder, and ccache for every compile, when they are installed (`brew install ninja ccache`).
# Each target compiles its own copy of JUCE, which is most of a cold build: ccache turns the second and later ones into cache hits.
# A build folder made by this script does not install into the system plugin folders (except Themis' on macOS: `THEMIS_INSTALL_AFTER_BUILD` defaults to ON there and the script does not change it; the other *_INSTALL_AFTER_BUILD options stay off). A folder that
# was configured with one of them ON keeps it (of a cache the script changes only the processors, when it was made for others): building its vst3 or au target then copies the plugin into
# ~/Library/Audio/Plug-Ins, replacing the copy there. A folder made before Harmonia and Hephaestus had the option takes its default, OFF.
set -euo pipefail

root="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
verbose=""; [ -z "${CI:-}" ] || verbose=1
fast=""; universal=""
args=()
for a in "$@"; do case "$a" in -v) verbose=1 ;; --fast) fast=1 ;; --universal) universal=1 ;; *) args+=("$a") ;; esac; done
set -- ${args[@]+"${args[@]}"}
[ $# -ge 1 ] || { sed -n '5,31p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'; exit 2; }

[ -z "$universal" ] || [ "$(uname)" = Darwin ] || { echo "--universal is for a Mac" >&2; exit 2; }
[ -z "$fast" ] || [ -z "$universal" ] || { echo "--fast or --universal, not both: --fast is for this machine" >&2; exit 2; }

# What the machine carries: a compiler of a JUCE file takes a core and up to 1.5 GB, and one that has to swap is slower than one fewer.
cores="$(sysctl -n hw.ncpu 2>/dev/null || nproc 2>/dev/null || echo 4)"
memory="$(($(sysctl -n hw.memsize 2>/dev/null || awk '/^MemTotal/ { print $2 * 1024 }' /proc/meminfo 2>/dev/null || echo 8589934592) / 1073741824))"
least() { local n="$1"; [ "$2" -ge "$n" ] || n="$2"; [ "$n" -ge 1 ] || n=1; echo "$n"; }
jobs="${PANTHEON_JOBS:-$(least "$cores" $((memory * 2 / 3)))}"

name="$1"; shift
if [ "$name" = suite ]; then
    [ $# -ge 1 ] || set -- bin
    # Up to three at a time: linking leaves cores idle that another module's compiler can use. xargs ends with an error if any module failed.
    at_once="$(least 3 "$(least $((cores / 3)) $((memory / 8)))")"
    export PANTHEON_JOBS="$(least "$cores" $((memory * 2 / 3 / at_once + 2)))"
    for d in "$root"/apps/*/CMakeLists.txt "$root"/plugins/*/CMakeLists.txt; do basename "$(dirname "$d")"; done \
        | xargs -P "$at_once" -I{} bash -c 'self="$1"; mode="$2"; verbose="$3"; name="$4"; shift 4; begin=$SECONDS; rc=0
            out="$("$self" ${mode:+"$mode"} ${verbose:+-v} "$name" "$@" 2>&1)" || rc=$?
            printf "%s\n== %s: %s in %ss\n" "$out" "$name" "$([ $rc = 0 ] && echo ok || echo FAILED)" "$((SECONDS - begin))"; exit $((rc != 0))' \
            _ "$root/scripts/build.sh" "${fast:+--fast}${universal:+--universal}" "$verbose" {} "$@"
    exit
fi
dir=""
for base in plugins apps; do [ -f "$root/$base/$name/CMakeLists.txt" ] && dir="$root/$base/$name"; done
[ -n "$dir" ] || { echo "no plugin or app called '$name' (see plugins/ and apps/)" >&2; exit 2; }
Name="$(tr '[:lower:]' '[:upper:]' <<< "${name:0:1}")${name:1}"
[ $# -ge 1 ] || set -- check

build="$dir/build${fast:+-fast}${universal:+-universal}"
processors=""
[ "$(uname)" != Darwin ] || processors="$([ -n "$universal" ] && echo "arm64;x86_64" || uname -m)"
logs="$build/logs"

if [ ! -f "$build/CMakeCache.txt" ]; then
    args=(-S "$dir" -B "$build" -DCMAKE_BUILD_TYPE=Release)
    command -v ninja >/dev/null && args+=(-G Ninja)
    command -v ccache >/dev/null && args+=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache -DCMAKE_OBJCXX_COMPILER_LAUNCHER=ccache)
    [ "$name" != themis ] || args+=(-DTHEMIS_BUILD_SMOKE=ON)   # its editor check, which is off by default
    [ -z "$processors" ] || args+=("-DCMAKE_OSX_ARCHITECTURES=$processors")
    [ -z "$fast" ] || args+=(-DPANTHEON_LTO=OFF)
    if [ -n "$fast$universal" ]; then
        [ "$dir" != "$root/plugins/$name" ] || args+=("-D$(tr '[:lower:]' '[:upper:]' <<< "$name")_INSTALL_AFTER_BUILD=OFF")   # apps have none
    fi
    cmake "${args[@]}" >/dev/null
    command -v ccache >/dev/null || echo "note: ccache is not installed; \`brew install ccache\` makes every later build of JUCE a cache hit" >&2
elif [ -n "$processors" ] && [ "$(sed -n 's/^CMAKE_OSX_ARCHITECTURES:[A-Z]*=//p' "$build/CMakeCache.txt")" != "$processors" ]; then
    echo "note: ${build#"$root/"} is now for this machine's processor only ($processors), so it is compiled again once" >&2
    cmake "-DCMAKE_OSX_ARCHITECTURES=$processors" "$build" >/dev/null
fi

# A CMakeLists.txt that changed since the last build may name new targets. CMake would find them only during the build, after the list below was
# read, and `bin` leaves out what is not in the list: so the build files are brought up to date first.
if [ -f "$build/build.ninja" ]; then
    ninja="$(sed -n 's/^CMAKE_MAKE_PROGRAM:[A-Z]*=//p' "$build/CMakeCache.txt")"
    refresh=("${ninja:-ninja}" -C "$build" build.ninja)
else
    refresh=(cmake "$build")
fi
refreshed="$("${refresh[@]}" 2>&1)" || { printf '%s\n' "$refreshed" | tail -n 30; echo "configuring $name FAILED" >&2; exit 1; }

# Under Ninja CMake's own `help` leaves out an executable named like its target (themis_tests), so Ninja is asked itself.
if [ -f "$build/build.ninja" ]; then
    targets="$("${ninja:-ninja}" -C "$build" -t targets all 2>/dev/null || true)"
else
    targets="$(cmake --build "$build" --target help 2>/dev/null || true)"
fi
has() { grep -qE "(^|[ .])$1(:| |$)" <<< "$targets"; }  # Makefiles list "... Name", Ninja lists "Name: phony"

build_list=(); run_list=(); group_list=()   # group_list[i] is the group for run_list[i], empty for all
add() { # add <target> <run?> [group]
    if has "$1"; then build_list+=("$1"); [ "$2" = run ] && { run_list+=("$1"); group_list+=("${3:-}"); }; return 0; fi
    return 1
}
# The source file with a check program's main, from the target's list in CMakeLists.txt.
main_of() {
    local f
    awk -v t="$1" '$0 ~ "(target_sources|add_executable) *\\( *" t "[ )]|(target_sources|add_executable) *\\( *" t "$" { on = 1 } on { print } on && /\)/ { on = 0 }' "$dir/CMakeLists.txt" \
        | { grep -oE '[A-Za-z0-9_./-]+\.cpp' || true; } | while read -r f; do
            if grep -qE '^int main *\(' "$dir/$f" 2>/dev/null; then echo "$f"; break; fi
        done
}
add_group() { # add_group <what> <group> <target>...: the first of the targets that exists, with the group
    local what="$1" group="$2" t file; shift 2
    [ -n "$group" ] || { echo "$what= needs a group" >&2; exit 2; }
    for t in "$@"; do
        has "$t" || continue
        file="$(main_of "$t")"
        # argv[1] compared with a literal is a command of the program's own (`selftest`, `--frames`), not a group
        if [ -z "$file" ] || ! { grep -q '"--group"' "$dir/$file" || sed -E 's/argv *\[1\] *\)* *[!=]= *"//g' "$dir/$file" | grep -E 'argv *\[1\]' >/dev/null; }; then   # not -q: it stops reading, and pipefail takes sed's broken pipe for "none"
            echo "$t takes no group (main in ${dir#"$root/"}/${file:-CMakeLists.txt} reads none): run it whole, with \`check\`" >&2; exit 2
        fi
        add "$t" run "$group"; return 0
    done
    echo "no program for $what= in $name" >&2; exit 2
}
for w in "$@"; do
    case "$w" in
        check) add "${Name}Tests" run || add "${name}_tests" run || { echo "no tests target for $name" >&2; exit 2; }
               add "${Name}UiCheck" run || add "${Name}DevTool" run || add "${Name}Smoke" run || { echo "no editor check for $name" >&2; exit 2; } ;;
        tests) add "${Name}Tests" run || add "${name}_tests" run || echo "no tests target for $name" >&2 ;;
        ui)    add "${Name}UiCheck" run   || add "${Name}DevTool" run || add "${Name}Smoke" run || echo "no UiCheck for $name" >&2 ;;
        tests=*) add_group tests "${w#*=}" "${Name}Tests" "${name}_tests" ;;
        ui=*)  add_group ui "${w#*=}" "${Name}UiCheck" "${Name}DevTool" "${Name}Smoke" ;;
        snap)  add "${Name}Snapshot" run  || echo "no Snapshot for $name" >&2 ;;
        host)  add "${Name}HostCheck" run || echo "no HostCheck for $name" >&2 ;;
        vst3)  add "${Name}_VST3" no      || echo "no VST3 target for $name" >&2 ;;
        au)    add "${Name}_AU" no        || echo "no AU target for $name" >&2 ;;
        app)   add "${Name}_Standalone" no || add "$Name" no || echo "no standalone for $name" >&2 ;;
        mcp)   add "${Name}Mcp" "$([ "${dir#"$root/plugins/"}" != "$dir" ] && echo run || echo no)" || echo "no MCP server for $name" >&2 ;;
        bin)   for t in _VST3 _AU Mcp; do add "$Name$t" no || true; done
               add "${Name}_Standalone" no || add "$Name" no || true ;;
        all)   add "${Name}Tests" run || add "${name}_tests" run || true
               add "${Name}UiCheck" run || add "${Name}DevTool" run || add "${Name}Smoke" run || true
               add "${Name}HostCheck" run || true
               for t in _VST3 _AU _Standalone; do add "$Name$t" no || true; done ;;
        *)     has "$w" && { build_list+=("$w"); case "$w" in *Tests|*UiCheck|*Snapshot|*HostCheck|*Smoke) run_list+=("$w"); group_list+=("");; esac; } || { echo "no target '$w' in $name" >&2; exit 2; } ;;
    esac
done
[ ${#build_list[@]} -gt 0 ] || { echo "nothing to build" >&2; exit 2; }

# What an agent or a person needs of a build log, each message once. errors: the compiler's and linker's errors with the lines under them.
# warnings: one line for each about this repository's own files (not JUCE's, nor what CMake generates), three of a kind at most, so that the
# many of one kind (GCC's -Wfloat-equal) do not hide a new one.
build_report() { # build_report <errors|warnings> <log>
    LC_ALL=C awk -v mode="$1" -v root="$root/" -v log_="${2#"$root/"}" '
        function out(s) { if (n < 60) print substr(s, 1, 300); else more++; n++ }
        { sub(/\r$/, ""); while (at = index($0, root)) $0 = substr($0, 1, at - 1) substr($0, at + length(root)) }
        mode == "warnings" {
            if (!match($0, /:[0-9]+(:[0-9]+)?: warning: /) || ($0 in seen)) next
            path = substr($0, 1, RSTART - 1)
            if (path ~ /^\// || path ~ /(^|\/)(build[^\/]*|_deps|third_party|JUCE)\//) next
            seen[$0] = 1; kind = match($0, /\[-W[^]]*\]$/) ? substr($0, RSTART) : "other"
            if (++count[kind] <= 3 && n < 20) out($0); else more++
            next
        }
        /required from here|in instantiation of/ { from = $0; next }
        !/ld: warning/ && /(^|[ :])(fatal )?error( [A-Z]+[0-9]+)?: |CMake Error|undefined reference to|multiple definition of|[Uu]ndefined symbols|symbol\(s\) not found|^ld: |collect2: |No rule to make|missing and no known rule|: not found|No space left/ {
            follow = 0
            if (!($0 in seen)) { seen[$0] = 1; if (from != "") out(from); out($0); follow = 3 }
            from = ""; next
        }
        /^\[[ 0-9]+[%\/]|^FAILED: |^ninja: |^g?make|^In file included|: (warning|note): |: In .*:$/ { follow = 0; next }
        follow > 0 && NF { out($0); follow-- }
        END { if (more) print "... " more " more " (mode == "warnings" ? "warnings" : "lines") " in " log_; exit n == 0 }' "$2"
}

# What matters of a check program that was run: the lines that mark a failure ("[FAIL] ...", Themis "[ FAIL ] name" and "  FAIL file:line")
# under the heading of their group, then the summary. A crash has no summary, so its last lines are shown.
check_report() { # check_report <program> <exit status> <log>
    local short="${3#"$root/"}" marked=0
    LC_ALL=C awk -v log_="$short" -v cap=60 '
        /^ *\[ ?FAIL ?\]/ || /^ *FAIL (line [0-9]+|[^ ]+:[0-9]+)/ || /^FAILED to / {
            found++
            if (n >= cap) { more++; next }
            if (heading != "") { print substr(heading, 1, 200); n++; heading = "" }
            print substr($0, 1, 400); n++; next
        }
        /^[^ \t]/ && !/^\[ *(OK|PASS) *\]/ && !/^(ALSA|JUCE) / { heading = $0 }
        END { if (more) print "... " more " more in " log_; exit found == 0 }' "$3" && marked=1
    if [ "$2" -ge 128 ] || { [ "$2" -ne 0 ] && [ "$marked" = 0 ]; }; then
        echo "$1 ended with status $2$([ "$marked" = 1 ] || echo " and marked no failure"); its last lines:"
        tail -n "$([ "$2" = 2 ] && echo 60 || echo 20)" "$3" | cut -c1-400   # 2: a group it does not know, answered with the list of groups
        echo "log: $short"
    else
        echo "$(awk 'NF { last = $0 } END { print last }' "$3") (log: $short)"
    fi
}

echo ">> building ${build_list[*]} (-j $jobs)"
if [ -n "$verbose" ]; then
    cmake --build "$build" --target "${build_list[@]}" -j "$jobs"
else
    mkdir -p "$logs"
    status=0
    cmake --build "$build" --target "${build_list[@]}" -j "$jobs" >"$logs/build.log" 2>&1 || status=$?
    if [ "$status" -ne 0 ]; then
        build_report errors "$logs/build.log" || tail -n 20 "$logs/build.log" | cut -c1-300
        echo "the build FAILED (log: ${logs#"$root/"}/build.log)"
        exit "$status"
    fi
    build_report warnings "$logs/build.log" || true
fi

# Line by line, so that a crash leaves its last lines in the log (macOS has no stdbuf; there the end of the output may be missing).
unbuffered=(); if command -v stdbuf >/dev/null; then unbuffered=(stdbuf -oL); fi
run_check() { # run_check <program> <executable> [argument...]
    local t="$1" rc=0; shift
    if [ -n "$verbose" ]; then (cd "$dir" && "$@"); return; fi
    { (cd "$dir" && exec ${unbuffered[@]+"${unbuffered[@]}"} "$@") >"$logs/$t.log" 2>&1; } 2>/dev/null || rc=$?
    check_report "$t" "$rc" "$logs/$t.log"
    return "$rc"
}

status=0; i=0
for t in ${run_list[@]+"${run_list[@]}"}; do
    group="${group_list[$i]}"; i=$((i + 1))
    group_args=()
    if [ -n "$group" ]; then
        grep -q '"--group"' "$dir/$(main_of "$t")" && group_args=(--group)
        group_args+=("$group")
    fi
    exe="$(find "$build" -type f -perm -u+x -name "$t" -not -path '*/CMakeFiles/*' 2>/dev/null | head -1)"
    [ -n "$exe" ] || { echo "built $t but did not find the executable" >&2; status=1; continue; }
    echo ">> running $t${group:+ $group}"
    case "$t" in
        *Snapshot) (cd "$dir" && "$exe" docs/screenshot.png) || status=1 ;;
        *HostCheck)
            vst3="$(find "$build" -type d -name '*.vst3' -path '*_artefacts/*' 2>/dev/null | head -1)"
            [ -n "$vst3" ] || { echo "$t loads the built VST3: build it too (scripts/build.sh $name vst3 host)" >&2; status=1; continue; }
            run_check "$t" "$exe" "$vst3" || status=1 ;;
        *DevTool)  run_check "$t" "$exe" selftest || status=1 ;;
        *Mcp)      run_check "$t" "$exe" --selftest || status=1 ;;
        *)         run_check "$t" "$exe" ${group_args[@]+"${group_args[@]}"} || status=1 ;;
    esac
done

# A server that was built says what the module really has: the documents' counts and the lists of scripts/claims.py are compared with it.
if [[ " ${build_list[*]} " == *" ${Name}Mcp "* ]]; then
    exe="$(find "$build" -type f -perm -u+x -name "${Name}Mcp" -not -path '*/CMakeFiles/*' 2>/dev/null | head -1)"
    [ -n "$exe" ] || { echo "built ${Name}Mcp but did not find the executable" >&2; exit 1; }
    python3 -I "$root/scripts/claims.py" live "$name" "$exe" || status=1
fi
exit $status
