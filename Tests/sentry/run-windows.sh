#!/usr/bin/env bash
# Tests crash reporting of the Windows apps (FFS_SENTRY=1) against a fake Sentry endpoint on 127.0.0.1, on Windows (Git Bash) or under Wine: the
# counterpart of run.sh, which is built on Xvfb, signals and a replaced HOME. The endpoint and the checks of the reports are the same.
#
#   (a) FFS_TEST_CRASH=segv (FreeFileSync), abort (RealTimeSync) and heap-corruption (FreeFileSync): a minidump upload arrives, with the expected
#       release, environment and app, without user name, computer name or home folder in the event, and without the environment, the command line
#       and the current folder in the dump (check_minidump.py)
#   (a) FFS_TEST_CRASH=fast-fail: the one kind of crash that is not reported (see "Crash reporting" in CONTRIBUTING.md): nothing arrives, nothing is kept
#   (b) FFS_TEST_CRASH=internal-error: an envelope arrives whose message has its paths scrubbed
#   (c) "don't send" (both apps): a real crash, nothing arrives, no dump is kept; and with FFS_NO_CRASH_REPORT=1 there is no reporter at all
#   (d) crashpad_handler.exe missing: FreeFileSync starts normally, no reporter
#   (f) not asked yet: an internal error and a crash are kept, not sent; the next start with the answer "send" sends both, "don't send" deletes them
#   (g) a running RealTimeSync follows "don't send" stored meanwhile
#   Not here: (h) and (o) of run.sh, which drive the GUI by keyboard.
#
# Usage: Tests/sentry/run-windows.sh <folder> [runner...]        e.g. "run-windows.sh apps wine"
#   <folder> holds the package of a Sentry build (FreeFileSync-<version>-windows-x86_64.zip, package-windows.sh) and windows-start-check.exe
#   SENTRY_TEST_DSN, SENTRY_TEST_ENVIRONMENT, WAIT_SECONDS: as for run.sh
# GitHub's own machines only: the apps ask Windows for the settings folder, so it can't be replaced; the test overwrites the user's
# GlobalSettings.xml and deletes the crash reports there. It refuses to run anywhere else, also on a self-hosted runner: that is somebody's computer.
set -euo pipefail
[ $# -ge 1 ] || { echo "usage: $0 <folder> [runner...]" >&2; exit 2; }
[ "${GITHUB_ACTIONS:-}" = true ] && [ "${RUNNER_ENVIRONMENT:-}" = github-hosted ] ||
    { echo "error: this test overwrites the user's FreeFileSync settings: machines of GitHub only, no self-hosted runner" >&2; exit 2; }
HERE="$(cd "$(dirname "$0")" && pwd)"; ROOT="$(cd "$HERE/../.." && pwd)"
APPS="$(cd "$1" && pwd)"; shift
RUNNER=("$@")
WINE=""; [ ${#RUNNER[@]} -eq 0 ] || WINE=1
export MSYS_NO_PATHCONV=1
DSN="${SENTRY_TEST_DSN:-http://testkey@127.0.0.1:38917/1}"
PORT="$(sed -nE 's#^[a-z]+://[^@/]*@127\.0\.0\.1:([0-9]+)/.*#\1#p' <<<"$DSN")"
[ -n "$PORT" ] || { echo "error: SENTRY_TEST_DSN must point to 127.0.0.1:<port>" >&2; exit 2; }
ENVIRONMENT="${SENTRY_TEST_ENVIRONMENT:-ci}"
WAIT_SECONDS="${WAIT_SECONDS:-60}"
VERSION="$(sed -n 's/^const char ffsVersion\[\] = "\([^"]*\)".*/\1/p' "$ROOT/FreeFileSync/Source/version/version.h")"
RELEASE_PREFIX="freefilesync@$VERSION+"
PYTHON="$(command -v python3 || command -v python)" || { echo "error: no Python" >&2; exit 2; }

if [ -n "$WINE" ]; then
    native() { winepath -w "$1"; }
    forPython() { echo "$1"; }
    settingsDirs=("${WINEPREFIX:-$HOME/.wine}"/drive_c/users/*/AppData/Roaming)
    [ -d "${settingsDirs[0]}" ] || { echo "error: no Wine user in ${WINEPREFIX:-$HOME/.wine}" >&2; exit 2; }
    SETTINGS="${settingsDirs[0]}/FreeFileSync"
    APP_USER="$(id -un)"; HOST_NAME="$(hostname)"
else
    native() { cygpath -w "$1"; }
    forPython() { cygpath -w "$1"; }
    SETTINGS="$(cygpath "$APPDATA")/FreeFileSync"
    APP_USER="$USERNAME"; HOST_NAME="$COMPUTERNAME"
fi

WORK="$APPS/sentry test" # a blank, as in many paths
rm -rf "$WORK"; mkdir -p "$WORK"
ZIPS=("$APPS"/FreeFileSync-*-windows-x86_64.zip)
[ ${#ZIPS[@]} -eq 1 ] && [ -f "${ZIPS[0]}" ] || { echo "error: no package in $APPS" >&2; exit 2; }
"$PYTHON" -I -m zipfile -e "$(forPython "${ZIPS[0]}")" "$(forPython "$WORK")"
BIN="$WORK/FreeFileSync/Bin"
[ -f "$BIN/crashpad_handler.exe" ] || { echo "error: the package has no crash reporting" >&2; exit 2; }
chmod +x "$BIN"/*.exe

run() { ${RUNNER[@]+"${RUNNER[@]}"} "$@"; }
app() { echo "$BIN/$1_x64.exe"; }
startCheck() { run "$APPS/windows-start-check.exe" "$@"; }

SERVER_PID=""
stop_server() { [ -z "$SERVER_PID" ] || { kill "$SERVER_PID" 2>/dev/null || true; wait "$SERVER_PID" 2>/dev/null || true; }; SERVER_PID=""; }
trap stop_server EXIT

FAILED=0 SKIPPED=0
pass() { echo "== ok: $1"; }
skip() { SKIPPED=$((SKIPPED + 1)); echo "== SKIPPED: $1"; }
fail()
{
    FAILED=$((FAILED + 1)); echo "::error::sentry test: $1"
    echo "    received: $(ls "$RECEIVED" 2>/dev/null | tr '\n' ' ')"
    find "$SETTINGS/CrashReports" -type f 2>/dev/null | sed "s#^$SETTINGS/#    db: #" | head -30 || true
    local log; for log in "$WORK/$NAME"/*.log; do [ ! -f "$log" ] || tail -n 30 "$log" | sed "s#^#    $(basename "$log"): #"; done
}

# poll <seconds> <command...>: true once the command succeeds
poll() { local end=$((SECONDS + $1)); shift; while ! "$@" 2>/dev/null; do [ "$SECONDS" -lt "$end" ] || return 1; sleep 0.2; done; }

handler_runs()
{
    if [ -n "$WINE" ]; then pgrep -f 'crashpad_handler\.exe' >/dev/null
    else grep -qi crashpad_handler <<<"$(tasklist.exe /FI "IMAGENAME eq crashpad_handler.exe")"; fi
}
handler_done() { ! handler_runs; }
# the handler ends after its app, once it has written and uploaded the report
wait_handler() { poll "$WAIT_SECONDS" handler_done || { echo "::warning::crashpad_handler.exe still runs"; return 0; }; }

database() { echo "$SETTINGS/CrashReports/$1"; }
count() { find "$1" -name "$2" 2>/dev/null | wc -l | tr -d ' '; } # <folder> <pattern>
requests() { count "$RECEIVED" request.json; }
requests_are() { [ "$(requests)" -ge "$1" ]; }
dumps() { count "$(database "$1")/reports" '*.dmp'; }
dumps_are() { [ "$(dumps "$1")" -eq "$2" ]; }
envelopes() { count "$(database "$1")/cache" '*.envelope'; }
envelopes_are() { [ "$(envelopes "$1")" -eq "$2" ]; }
nothing_kept() { dumps_are "$1" 0 && envelopes_are "$1" 0; }
consent_is() { [ "$(cat "$(database "$1")/user-consent")" = "$2" ]; }

# scenario <name>: no settings and reports of an earlier one, and a new endpoint
scenario()
{
    NAME="$1"; RECEIVED="$WORK/$NAME/received"
    echo "-- $NAME"
    stop_server; wait_handler
    rm -rf "${SETTINGS:?}/CrashReports" "$SETTINGS/GlobalSettings.xml" "$SETTINGS"/LastRun.*
    mkdir -p "$SETTINGS" "$RECEIVED"
    "$PYTHON" -I "$(forPython "$HERE/fake_sentry.py")" "$(forPython "$RECEIVED")" "$PORT" > "$WORK/$NAME/server.log" 2>&1 &
    SERVER_PID=$!
    poll "$WAIT_SECONDS" grep -q '^port ' "$WORK/$NAME/server.log" || { cat "$WORK/$NAME/server.log"; echo "error: the fake endpoint did not start" >&2; exit 2; }
}

# answer <true|false|none>: GlobalSettings.xml with this answer to the first-start notice (see settings() in run.sh)
answer()
{
    { printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<FreeFileSync XmlType="GLOBAL" XmlFormat="28">' \
          '    <Language Code="en_US"/>' '    <ColorTheme Appearance="Default"/>' \
          "    <LastOnlineCheck>$(date +%s)</LastOnlineCheck>" "    <LastOnlineVersion>$VERSION</LastOnlineVersion>" "    <WelcomeDialogVersion>$VERSION</WelcomeDialogVersion>"
      [ "$1" = none ] || echo "    <CrashReports Enabled=\"$1\"/>"
      echo '</FreeFileSync>'; } > "$SETTINGS/GlobalSettings.new"
    mv -f "$SETTINGS/GlobalSettings.new" "$SETTINGS/GlobalSettings.xml"
}

# the exit code (signed, as windows-start-check.exe wants it) of a program that ended with this exception
SEGV=-1073741819            # 0xC0000005 STATUS_ACCESS_VIOLATION
HEAP_CORRUPTION=-1073740940 # 0xC0000374 STATUS_HEAP_CORRUPTION
FAST_FAIL=-1073740791       # 0xC0000409 STATUS_STACK_BUFFER_OVERRUN: what Windows returns for every fast-fail
ABORT=1073741845            # 0x40000015 STATUS_FATAL_APP_EXIT
DISCARDED=-36863            # 0xFFFF7001: Crashpad's code for "crashed, no dump wanted"

# crash <app> <FFS_TEST_CRASH> <exit code>: the app starts, crashes and ends with that code. Its environment, command line and current folder have
# texts that must not be in the dump (dump_clean); it crashes before it opens the file
crash()
{
    local file="private job.ffs_batch"; [ "$1" != RealTimeSync ] || file="private job.ffs_real"
    mkdir -p "$WORK/private folder"
    ( cd "$WORK/private folder" && FFS_TEST_PRIVATE=private-value FFS_TEST_CRASH="$2" startCheck --no-window --exit-code "$3" --timeout "$WAIT_SECONDS" \
        '-' "$(native "$(app "$1")")" "$(native "$WORK")\\$file" ) 2>&1 | tee -a "$WORK/$NAME/crash.log" | sed 's/^/    /'
}

# start <app> [environment assignments...]: in the background, until stop
APP_PID=""
start() { local bin; bin="$(app "$1")"; shift; ( exec env "$@" ${RUNNER[@]+"${RUNNER[@]}"} "$bin" >> "$WORK/$NAME/app.log" 2>&1 ) & APP_PID=$!; }
stop()
{
    kill -KILL "$APP_PID" 2>/dev/null || true; wait "$APP_PID" 2>/dev/null || true; APP_PID=""; wait_handler
    # it must have been the app itself, not only a starter of Wine's
    if [ -n "$WINE" ] && pgrep -f '_x64\.exe' >/dev/null; then fail "$NAME: the app still runs after it was killed"; fi
}

# dump_clean <request folder>: the dump has no data of the process as a whole, such as the environment block
dump_clean()
{
    "$PYTHON" -I -X utf8 "$(forPython "$HERE/check_minidump.py")" "$(forPython "$1/part-upload_file_minidump")" \
        "$APP_USER" "$HOST_NAME" 'USERNAME=' 'COMPUTERNAME=' 'USERPROFILE=' private-value 'private job' 'private folder' | sed 's/^/    /'
}

# report_ok <crash|internal> <minidump|envelope> <app>: the first request of that kind passes check_report.py, a dump also dump_clean
report_ok()
{
    local dirs=("$RECEIVED"/*-"$2"/)
    [ -f "${dirs[0]}/request.json" ] || { echo "    no $2 arrived"; return 1; }
    "$PYTHON" -I -X utf8 "$(forPython "$HERE/check_report.py")" "$1" "$(forPython "${dirs[0]%/}")" "$RELEASE_PREFIX" "$ENVIRONMENT" "$3" "$APP_USER" "$HOST_NAME" 'C:\Users' 'C:\\Users' | sed 's/^/    /' || return 1 # in JSON: C:\\Users
    [ "$2" != minidump ] || dump_clean "${dirs[0]%/}"
}

#------------------------------------------------------------------------------------------------------------------------
crash_test() # <name> <app> <FFS_TEST_CRASH> <exit code>
{
    scenario "$1"; answer true
    if ! crash "$2" "$3" "$4"; then fail "$1: $2 did not crash as expected"
    elif ! poll "$WAIT_SECONDS" requests_are 1; then fail "$1: no crash report of $2 ($3) arrived"
    elif ! report_ok crash minidump "$2"; then fail "$1: crash report of $2 ($3)"
    else pass "$1: crash report of $2 ($3) arrived and is clean"; fi
}
crash_test a-segv  FreeFileSync segv  "$SEGV"
crash_test a-abort RealTimeSync abort "$ABORT"
if [ -n "$WINE" ]; then
    skip "a-heap-corruption (up to Windows: whether it finds the corruption)"
    skip "a-fast-fail (up to Windows: which crashes it hides from the program)"
else
    crash_test a-heap-corruption FreeFileSync heap-corruption "$HEAP_CORRUPTION"

    scenario a-fast-fail; answer true
    if ! crash FreeFileSync fast-fail "$FAST_FAIL"; then fail "$NAME: FreeFileSync did not end with a fast-fail"
    else
        wait_handler; sleep 2
        if [ "$(requests)" -eq 0 ] && nothing_kept FreeFileSync; then pass "$NAME: not reported, as documented"
        else fail "$NAME: it is reported after all: correct CONTRIBUTING.md"; fi
    fi
fi

scenario b-internal; answer true
start FreeFileSync FFS_TEST_CRASH=internal-error
if ! poll "$WAIT_SECONDS" requests_are 1; then fail "$NAME: no internal error arrived"
elif ! report_ok internal envelope FreeFileSync; then fail "$NAME: internal error"
else pass "$NAME: internal error arrived, scrubbed"; fi
stop

for name in FreeFileSync RealTimeSync; do
    scenario "c-dont-send-$name"; answer false
    if ! crash "$name" segv "$DISCARDED"; then fail "$NAME: $name did not crash, or its crash was not discarded"
    else
        wait_handler; sleep 1
        if [ "$(requests)" -eq 0 ] && nothing_kept "$name"; then pass "$NAME: crashed, no dump kept, nothing arrived"
        else fail "$NAME: something was kept or sent"; fi
    fi
done

normal_start() { startCheck --timeout "$WAIT_SECONDS" '^FreeFileSync [0-9.]+ ' "$(native "$1")" 2>&1 | tee "$WORK/$NAME/start.log" | sed 's/^/    /'; }
scenario c-environment; answer true
if FFS_NO_CRASH_REPORT=1 FFS_TEST_CRASH=segv normal_start "$(app FreeFileSync)" && [ "$(requests)" -eq 0 ] && [ ! -e "$SETTINGS/CrashReports" ]; then
    pass "$NAME: FFS_NO_CRASH_REPORT=1: starts normally, no reporter"
else fail "$NAME: FFS_NO_CRASH_REPORT=1 is ignored, or FreeFileSync does not start"; fi

scenario d-no-handler; answer true
mv "$BIN/crashpad_handler.exe" "$WORK/"
if FFS_TEST_CRASH=segv normal_start "$(app FreeFileSync)" && [ "$(requests)" -eq 0 ] && [ ! -e "$SETTINGS/CrashReports" ]; then
    pass "$NAME: starts without crashpad_handler.exe, no reporter"
else fail "$NAME: FreeFileSync does not start without crashpad_handler.exe, or reports"; fi
mv "$WORK/crashpad_handler.exe" "$BIN/"

for next in true false; do
    scenario "f-kept-then-$next"; answer none
    start FreeFileSync FFS_TEST_CRASH=internal-error
    poll "$WAIT_SECONDS" envelopes_are FreeFileSync 1 || true
    stop
    crash FreeFileSync segv "$SEGV" || true
    wait_handler; sleep 1
    if [ "$(requests)" -ne 0 ]; then fail "$NAME: not asked yet, but a report arrived"; continue; fi
    if ! envelopes_are FreeFileSync 1 || ! dumps_are FreeFileSync 1; then fail "$NAME: not asked yet: expected 1 envelope and 1 dump, found $(envelopes FreeFileSync) and $(dumps FreeFileSync)"; continue; fi
    answer "$next"
    start FreeFileSync
    if [ "$next" = true ]; then
        if ! poll "$WAIT_SECONDS" requests_are 2; then fail "$NAME: after \"send\" $(requests) of 2 kept reports arrived"
        elif ! report_ok internal envelope FreeFileSync || ! report_ok crash minidump FreeFileSync; then fail "$NAME: kept reports"
        else pass "$NAME: kept while not asked, both sent after \"send\""; fi
        stop
    else
        poll "$WAIT_SECONDS" nothing_kept FreeFileSync || true
        stop; sleep 1
        if [ "$(requests)" -eq 0 ] && nothing_kept FreeFileSync; then pass "$NAME: kept while not asked, deleted after \"don't send\", nothing arrived"
        else fail "$NAME: after \"don't send\" something was kept or sent"; fi
    fi
done

scenario g-follows; answer true
start RealTimeSync FFS_CRASH_REPORT_WATCH_MS=200
if ! poll "$WAIT_SECONDS" consent_is RealTimeSync 1; then fail "$NAME: RealTimeSync did not apply the stored \"send\""
else
    answer false # what FreeFileSync writes when the user answers "don't send"
    if poll 20 consent_is RealTimeSync 0; then pass "$NAME: a running RealTimeSync applied \"don't send\""
    else fail "$NAME: a running RealTimeSync did not apply \"don't send\""; fi
fi
stop
[ "$(requests)" -eq 0 ] || fail "$NAME: a report arrived"

stop_server
rm -rf "${SETTINGS:?}/CrashReports" "$SETTINGS/GlobalSettings.xml"
rm -rf "$WORK" || echo "::warning::cannot remove $WORK"
echo "== sentry tests: $([ "$FAILED" -eq 0 ] && echo "all passed" || echo "$FAILED FAILED"), $SKIPPED skipped"
[ "$FAILED" -eq 0 ]
