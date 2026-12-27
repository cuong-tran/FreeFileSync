#!/usr/bin/env bash
# Run one test program or script in CI, keep its output, and show at the end what matters: its totals and the failing tests, in the
# log, as an annotation and in the job summary (used by mac-runner.yml). Ends with the command's exit code.
#   run-test-step.sh <title> <log file> <command> [<argument>...]
# Understands the output of zen_test and sync_test (Tests/zen/main.cpp: "== <test>", "   <n> failure(s)", "== ... test cases, ...") and
# of Tests/zip_afs/run.sh ("OK" per check, "FAILED: ...").
# EXPECT_RED=true: a failure is announced as a warning, not an error (a try/<task>-red branch)
set -uo pipefail
[ $# -ge 3 ] || { echo "usage: $0 <title> <log file> <command> [<argument>...]" >&2; exit 2; }
title="$1" log="$2"
shift 2
mkdir -p "$(dirname "$log")"

"$@" 2>&1 | tee "$log"
rc=${PIPESTATUS[0]}

# totals: the test programs' own summary lines; the ZIP tests print one "OK" per check instead
totals="$(sed -nE 's/^== ((zen|sync) tests: .*)$/\1/p' "$log")"
if [ -z "$totals" ] && grep -qx 'OK' "$log"; then totals="$(grep -cx 'OK' "$log") ZIP checks OK"; fi

# failing tests: the names above a "<n> failure(s)" line, and a test the program didn't come back from (no summary after it)
failing="$(awk '
    /^== [A-Za-z0-9_]+$/                 { name = $2; next }
    /^ +[0-9]+ failure\(s\)$/            { print name; next }
    /^== (zen|sync) tests: /             { name = "" }
    END                                  { if (rc != 0 && name != "") print name " (the program ended there)" }' rc="$rc" "$log")"
messages="$(grep -E 'FAILED: ' "$log" | sed "s#$HOME#~#g" | sed -n 1,20p || true)"

result=passed
[ "$rc" = 0 ] || result="FAILED (exit code $rc)"
echo "== $title: $result"
[ -z "$totals" ] || sed 's/^/   /' <<< "$totals"
if [ "$rc" != 0 ]; then
    names="$(paste -sd, - <<< "$failing" | sed 's/,/, /g')"
    if [ -n "$failing" ]; then echo "   failing tests: $names"; fi
    [ -z "$messages" ] || sed 's/^/   /' <<< "$messages"
    level=error
    [ "${EXPECT_RED:-false}" != true ] || level=warning
    echo "::$level title=$title::${names:-exit code $rc, no failing test named: see the log}"
fi
if [ -n "${GITHUB_STEP_SUMMARY:-}" ]; then
    {
        echo "**$title**: $result"
        [ -z "$totals" ] || sed 's/^/- /' <<< "$totals"
        if [ "$rc" != 0 ] && [ -n "$failing" ]; then sed 's/^/- failing: `/; s/$/`/' <<< "$failing"; fi
        echo
    } >> "$GITHUB_STEP_SUMMARY"
fi
exit "$rc"
