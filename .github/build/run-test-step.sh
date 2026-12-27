#!/usr/bin/env bash
# Run one test program or script in CI, keep its output, and show at the end what matters: its totals and the failing tests, in the
# log, as an annotation and in the job summary (used by mac-runner.yml). Ends with the command's exit code.
#   run-test-step.sh <title> <log file> <command> [<argument>...]
# Understands the output of zen_test and sync_test (Tests/zen/main.cpp: "== <test>", "<file>:<line>: FAILED: ...", "   <n> failure(s)",
# "== ... test cases, ...") and of Tests/zip_afs/run.sh ("OK" per archive, "FAILED: ..."; its checks have no names).
# Step output tests-failed=true: at least one test really failed (a failed check, or a crash inside a zen or sync test). A command can
# fail without that: a fixture that could not be made, a full disk, a test program that doesn't start; also a ZIP test program that
# crashes before a check has failed, because the ZIP tests have no names to tell where.
# EXPECT_RED=true (a try/<task>-red branch): failing tests are announced as a warning, not an error
set -uo pipefail
[ $# -ge 3 ] || { echo "usage: $0 <title> <log file> <command> [<argument>...]" >&2; exit 2; }
title="$1" log="$2"
shift 2
mkdir -p "$(dirname "$log")"

"$@" 2>&1 | tee "$log"
rc=${PIPESTATUS[0]}

# totals: the test programs' own summary lines; the ZIP tests print one "OK" per archive instead
totals="$(sed -nE 's/^== ((zen|sync) tests: .*)$/\1/p' "$log")"
if [ -z "$totals" ] && grep -qx 'OK' "$log"; then totals="$(grep -cx 'OK' "$log") ZIP checks OK"; fi

# failing tests: the names above a "<n> failure(s)" line, and a test in which the program crashed (ended by a signal that a crash
# raises: 128 + SIGILL, SIGTRAP, SIGABRT, SIGFPE, SIGBUS, SIGSEGV; not SIGKILL or SIGTERM). "== fixtures" and "== test" are headings
# of the run.sh scripts, no tests
crashed=0
case "$rc" in 132|133|134|136|138|139) crashed=1 ;; esac
failing="$(awk -v crashed="$crashed" '
    /^== (test|fixtures|engine)$/        { name = ""; next }
    /^== [A-Za-z0-9_]+$/                 { name = $2; next }
    /^ +[0-9]+ failure\(s\)$/            { if (name != "") print name; next }
    /^== (zen|sync) tests: /             { name = "" }
    END                                  { if (crashed && name != "") print name " (crashed)" }' "$log")"

# the failed checks, without this machine's folders and names: they also go into the summary, which no mask covers for certain
messageFile="$(mktemp "$(t="${TMPDIR:-/tmp}"; echo "${t%/}")/run-test-step.XXXXXX")"
trap 'rm -f "$messageFile"' EXIT
grep -E '^(.*:[0-9]+: )?FAILED: ' "$log" | sed -n 1,20p | sed -e "s#${GITHUB_WORKSPACE:-$PWD}/##g" -e "s#$HOME#~#g" > "$messageFile"
messages="$(cat "$messageFile")"
testsFailed=false
if [ "$rc" != 0 ] && [ -n "$failing$messages" ]; then testsFailed=true; fi
if "$(dirname "$0")/mac-runner.sh" scrub "$messageFile"; then
    messages="$(cat "$messageFile")"
elif [ -n "$messages" ]; then
    messages="(failed checks not shown here: removing private names from them failed; see the log)"
fi
[ -z "${GITHUB_OUTPUT:-}" ] || echo "tests-failed=$testsFailed" >> "$GITHUB_OUTPUT"

indent() { sed "s/^/$1/"; } # <prefix>
result=passed
[ "$rc" = 0 ] || result="FAILED (exit code $rc)"
echo "== $title: $result"
[ -z "$totals" ] || indent '   ' <<< "$totals"
if [ "$rc" != 0 ]; then
    if [ -n "$failing" ]; then
        what="$(paste -sd, - <<< "$failing" | sed 's/,/, /g')"
        echo "   failing tests: $what"
    elif [ -n "$messages" ]; then
        what="$(sed -n 1,3p <<< "$messages" | paste -sd'|' - | sed 's/|/ | /g')"
    else
        what="exit code $rc without a failing test: not a test failure, see the log"
        echo "   $what"
    fi
    [ -z "$messages" ] || indent '   ' <<< "$messages"
    level=error
    if [ "${EXPECT_RED:-false}" = true ] && [ "$testsFailed" = true ]; then level=warning; fi
    echo "::$level title=$title::${what//%/%25}"
fi
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    {
        echo "**$title**: $result"
        [ -z "$totals" ] || indent '- ' <<< "$totals"
        if [ "$rc" != 0 ]; then
            [ -z "$failing" ] || indent '- failing: ' <<< "$failing"
            [ -n "$failing$messages" ] || echo "- $what"
            # as code: a message may contain anything
            [ -z "$messages" ] || { echo; indent '    ' <<< "$messages"; }
        fi
        echo
    } >> "$GITHUB_STEP_SUMMARY"
fi
exit "$rc"
