#!/usr/bin/env bash
# End-to-end test of crash reporting (zen/crash_report.h) against a fake Sentry endpoint on 127.0.0.1 (fake_sentry.py):
#   (a) FFS_TEST_CRASH=segv, segv-thread (FreeFileSync; on the main and on another thread) and abort (RealTimeSync): a minidump upload arrives, with the expected release,
#       environment and app tag, and no user name, host name or home folder in sentry-native's event and breadcrumbs, and
#       without the arguments and the environment of the app in the dump (check_minidump.py; see dump_clean)
#   (b) FFS_TEST_CRASH=internal-error (FreeFileSync): an envelope arrives whose message has its paths scrubbed
#   (c) reporting turned off: GlobalSettings.xml <CrashReports Enabled="false"/> (both apps): a real crash, nothing arrives;
#       FFS_NO_CRASH_REPORT=1: no reporter, so no test crash either: the app starts normally, nothing arrives
#   (d) crashpad_handler missing: FreeFileSync starts normally (.github/build/check-app-starts.sh), nothing arrives
#   (f) not asked yet (no answer stored): an internal error and a crash are kept, not sent; the next start with the answer
#       "send" sends both, the answer "don't send" deletes them
#   (g) RealTimeSync running with "send" follows "don't send" stored meanwhile (by FreeFileSync), without a restart
#   (h) two FreeFileSync processes: the user answers the first-start notice with "don't send" (keyboard, xdotool) in a
#       running one, which stores it at once; a second one started then crashes and sends nothing. And a process with no
#       answer of its own (another GlobalSettings.xml) leaves the recorded "send" as it is but sends nothing of its own
#   (o) screenshot of the options dialog with the crash report checkbox (SCREENSHOT_DIR=<folder> keeps it); without an
#       answer, OK in the options dialog and a normal exit store no consent
#   (a), (b) and (f) store the answer "send" in GlobalSettings.xml: without an answer nothing is sent
#   (e) only with --default-build: the given binaries of a default build contain no sentry symbols or strings, and not the DSN
#
# macOS: the same scenarios with the app bundles (crashpad_handler in Contents/MacOS, settings and the report database in
#   ~/Library/Application Support/FreeFileSync), started without Xvfb; (c)'s and (d)'s start checks use check-mac-app-starts.sh.
#   (h) and (o) drive the GUI with xdotool and are skipped there, saying so in the log. <bin folder> is Build/Bin/macos-<arch>.
#
# Usage: Tests/sentry/run.sh [<bin folder>]          (a) to (d) on a FFS_SENTRY=1 build (default: FreeFileSync/Build/Bin)
#        Tests/sentry/run.sh --default-build <binary>...   (e)
#   SENTRY_TEST_DSN          the DSN the Sentry build was made with (default http://testkey@127.0.0.1:38917/1); the fake
#                            endpoint listens on its port. A real DSN in SENTRY_DSN is also looked for in (e), never printed.
#   SENTRY_TEST_ENVIRONMENT  environment the build was made with (default ci)
#   FFS_EXE, RTS_EXE         binary names in the bin folder (default FreeFileSync_<arch>, RealTimeSync_<arch>)
#   WAIT_SECONDS             longest wait for an upload (default 60); waits poll, they don't sleep for fixed times
#   SCREENSHOT_DIR           keep the screenshots of (h) and (o) there
#   SENTRY_TEST_FAILURE_DIR  keep a failed scenario's files there: the apps' output and, for (h) and (o), a screenshot and the
#                            X window list and tree taken where the GUI driving gave up
#   SENTRY_TEST_NO_CRASH_CAPTURE=<reason>  skip the scenarios that need a real crash captured ((a), (c) setting, (f)), printing the
#                            reason: for environments where Crashpad catches no crashes, e.g. x86_64 apps under Rosetta 2
# Build first, e.g.: FFS_SENTRY=1 SENTRY_DSN=http://testkey@127.0.0.1:38917/1 SENTRY_ENVIRONMENT=ci .github/build/build-free-file-sync.sh
# Needs python3, xvfb-run and xdotool (and for (d) what check-app-starts.sh needs). Started as root, the apps run as "nobody":
# as root FreeFileSync keeps its settings in root's home, not in $HOME.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
HERE="$ROOT/Tests/sentry"
DSN="${SENTRY_TEST_DSN:-http://testkey@127.0.0.1:38917/1}"
WAIT_SECONDS="${WAIT_SECONDS:-60}"

#------------------------------------------------------------------------------------------------------------------------
# (e) default build: no Sentry code, no DSN
if [ "${1:-}" = --default-build ]; then
    shift
    [ $# -gt 0 ] || { echo "usage: $0 --default-build <binary>..." >&2; exit 2; }
    failed=0
    for bin in "$@"; do
        [ -f "$bin" ] || { echo "error: $bin not found" >&2; exit 2; }
        # sentry-native's own markers only: not "sentry" alone, which is also in C++ library names (std::basic_ostream::sentry,
        # mangled "...6sentryC1...") and, case-insensitively, in wxWidgets' "HasEntry". Captured first, so that grep -q can't
        # kill strings/nm with SIGPIPE.
        strs="$(strings -a "$bin")"
        syms="$(nm -C "$bin" 2>/dev/null || true)" # nothing for a stripped binary: the strings check covers it
        # matches captured first: in "grep | head" grep can die of SIGPIPE, which pipefail turns into "no match"
        found="$(grep -E 'sentry[_.-]|getsentry|[Cc]rashpad' <<<"$strs" || true)"
        if [ -n "$found" ]; then sed -n 1,5p <<<"$found"; echo "FAILED: $bin contains sentry strings" >&2; failed=1; fi
        found="$(grep -E 'sentry_|crashpad::' <<<"$syms" || true)"
        if [ -n "$found" ]; then sed -n 1,5p <<<"$found"; echo "FAILED: $bin contains sentry symbols" >&2; failed=1; fi
        for dsn in "$DSN" "${SENTRY_DSN:-}"; do
            [ -n "$dsn" ] || continue
            if grep -qF -- "$dsn" <<<"$strs"; then echo "FAILED: $bin contains a DSN" >&2; failed=1; fi
        done
        [ "$failed" = 0 ] && echo "ok: $(basename "$bin") has no sentry code and no DSN"
    done
    exit "$failed"
fi

#------------------------------------------------------------------------------------------------------------------------
OS="$(uname -s)"
ARCH="${ARCH:-$(uname -m)}"
if [ "$OS" = Darwin ]; then
    ((BASH_VERSINFO[0] > 4 || (BASH_VERSINFO[0] == 4 && BASH_VERSINFO[1] >= 4))) || { echo "error: needs bash 4.4 or later (macOS: brew install bash)" >&2; exit 2; }
    BIN_DIR="$(realpath "${1:-$ROOT/FreeFileSync/Build/Bin/macos-$ARCH}")"
    FFS="$BIN_DIR/FreeFileSync.app/Contents/MacOS/FreeFileSync"
    RTS="$BIN_DIR/RealTimeSync.app/Contents/MacOS/RealTimeSync"
    HANDLERS=("$(dirname "$FFS")/crashpad_handler" "$(dirname "$RTS")/crashpad_handler")
    RES_DIR="$BIN_DIR/FreeFileSync.app/Contents/Resources"
else
    BIN_DIR="$(realpath -- "${1:-$ROOT/FreeFileSync/Build/Bin}")"
    FFS="$BIN_DIR/${FFS_EXE:-FreeFileSync_$ARCH}"
    RTS="$BIN_DIR/${RTS_EXE:-RealTimeSync_$ARCH}"
    HANDLERS=("$BIN_DIR/crashpad_handler")
    RES_DIR="$(dirname "$BIN_DIR")/Resources"
fi
# cfg_dir <home>: the apps' configuration folder (GlobalSettings.xml, CrashReports/)
cfg_dir()
{
    if [ "$OS" = Darwin ]; then echo "$1/Library/Application Support/FreeFileSync"; else echo "$1/.config/FreeFileSync"; fi
}
ENVIRONMENT="${SENTRY_TEST_ENVIRONMENT:-ci}"
VERSION="$(sed -n 's/^const char ffsVersion\[\] = "\([^"]*\)".*/\1/p' "$ROOT/FreeFileSync/Source/version/version.h")"
RELEASE_PREFIX="freefilesync@$VERSION+"
PORT="$(sed -nE 's#^[a-z]+://[^@/]*@127\.0\.0\.1:([0-9]+)/.*#\1#p' <<<"$DSN")"
[ -n "$PORT" ] || { echo "error: SENTRY_TEST_DSN must point to 127.0.0.1:<port>" >&2; exit 2; }
for f in "$FFS" "$RTS" "${HANDLERS[@]}"; do
    [ -x "$f" ] || { echo "error: $f not found: build with FFS_SENTRY=1 first (see the header of $0)" >&2; exit 2; }
done
ffsStrings="$(strings -a "$FFS")" # captured first: "grep -q" on a pipe ends strings with SIGPIPE
grep -qF -- "$DSN" <<<"$ffsStrings" || { echo "error: $FFS was not built with SENTRY_DSN=$DSN" >&2; exit 2; }
unset ffsStrings

WORK="$(mktemp -d "$(t="${TMPDIR:-/tmp}"; echo "${t%/}")/sentry-test.XXXXXX")" # explicit template (TMPDIR without its trailing slash): macOS 27's mktemp -d ignores TMPDIR
SERVER_PID=""
cleanup()
{
    [ -z "$SERVER_PID" ] || kill "$SERVER_PID" 2>/dev/null || true
    pkill -f -- "--database=$WORK/" 2>/dev/null || true # crashpad_handler processes of this run
    rm -rf "$WORK"
}
trap cleanup EXIT
chmod 755 "$WORK"

# the user the apps run as: the caller, or "nobody" when started as root (see above)
RUN_AS=()
APP_USER="$(id -un)"
if [ "$(id -u)" -eq 0 ]; then
    RUN_AS=(setpriv --reuid="$(id -u nobody)" --regid="$(id -g nobody)" --init-groups --)
    APP_USER=nobody
fi
# never empty: nothing would look for it then (uname -n: POSIX, for machines without the hostname command)
HOST_NAME="$(hostname 2>/dev/null || true)"
[ -n "$HOST_NAME" ] || HOST_NAME="$(uname -n)"
[ -n "$APP_USER" ] && [ -n "$HOST_NAME" ] || { echo "error: no user name or host name to look for in the reports" >&2; exit 2; }
# texts that must not be in an event: user and host name (only when long enough to be meaningful), the app's home folder, the made-up texts below
forbidden()
{
    local words=("$1" "$PRIVATE_VALUE" "$PRIVATE_FOLDER")
    [ "${#APP_USER}" -ge 3 ] && words+=("$APP_USER")
    [ "${#HOST_NAME}" -ge 3 ] && words+=("$HOST_NAME")
    printf '%s\n' "${words[@]}"
}

# made-up texts that private_crash puts into the app's environment and into an argument; dump_clean looks for them in the dump
marker="$(od -An -N8 -tx1 /dev/urandom | tr -d ' \n')"
[ "${#marker}" -eq 16 ] || { echo "error: no random marker" >&2; exit 2; }
PRIVATE_VALUE="private-value-$marker"
PRIVATE_FOLDER="private-folder-$marker"
python3 -I "$HERE/check_minidump_selftest.py" || { echo "error: check_minidump.py does not work here" >&2; exit 2; }

# placeholder for the image the upstream source zip lacks (see linux-build.yml): a first start would show an error otherwise
if [ ! -f "$RES_DIR/Animal.dat" ]; then
    python3 -I - "$RES_DIR/Animal.dat" <<'EOF' # an 8x8 gray JPEG (the welcome dialog loads it as JPEG)
import base64, sys
open(sys.argv[1], "wb").write(base64.b64decode(
    "/9j/4AAQSkZJRgABAQAAAAAAAAD/2wBDABALDA4MChAODQ4SERATGCgaGBYWGDEjJR0oOjM9PDkzODdASFxOQERXRTc4UG1RV19iZ2hnPk1xeXBkeFxlZ2P/wAALCAAIAAgBAREA/8QAFAABAAAAAAAAAAAAAAAAAAAAAf/EABQQAQAAAAAAAAAAAAAAAAAAAAD/2gAIAQEAAD8AH//Z"))
EOF
    PLACEHOLDER="$RES_DIR/Animal.dat"
    trap 'cleanup; rm -f "$PLACEHOLDER"' EXIT
fi

FAILED=()
pass() { echo "== ok: $1"; }
fail() { echo "== FAILED: $1" >&2; FAILED+=("$1"); keep_failure "${1%%:*}"; }
# keep_failure <name>: copy the scenario's output, screenshots and window dumps to SENTRY_TEST_FAILURE_DIR
keep_failure()
{
    [ -n "${SENTRY_TEST_FAILURE_DIR:-}" ] || return 0
    local to="$SENTRY_TEST_FAILURE_DIR/$1" f
    mkdir -p "$to"
    for f in "$WORK/$1"/*.{log,txt,png,xml} "$(cfg_dir "$WORK/$1/home")/GlobalSettings.xml"; do
        [ ! -f "$f" ] || cp "$f" "$to/" || true
    done
}

# start_server <name>: fake endpoint for one scenario; its requests go to $WORK/<name>/received
start_server()
{
    mkdir -p "$WORK/$1/received"
    touch "$WORK/$1/start-marker" # crash reports newer than this belong to the scenario (show_logs)
    python3 -I "$HERE/fake_sentry.py" "$WORK/$1/received" "$PORT" > "$WORK/$1/server.log" 2>&1 &
    SERVER_PID=$!
    local i
    for (( i = 0; i < WAIT_SECONDS * 10; ++i )); do
        if grep -q '^port ' "$WORK/$1/server.log" 2>/dev/null; then
            [ "$i" -lt 20 ] || echo "note: the fake endpoint took $((i / 10)) s to start" >&2
            return 0
        fi
        kill -0 "$SERVER_PID" 2>/dev/null || break
        sleep 0.1
    done
    cat "$WORK/$1/server.log" >&2
    echo "error: the fake endpoint did not start on port $PORT" >&2
    exit 2
}
stop_server() { kill "$SERVER_PID" 2>/dev/null || true; wait "$SERVER_PID" 2>/dev/null || true; SERVER_PID=""; }

# new_home <name>: an empty home folder for the app's user
new_home()
{
    mkdir -p "$WORK/$1/home"
    [ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$1"
    echo "$WORK/$1/home"
}

# run_app <name> <binary> <env assignments...>: start the app under Xvfb; return once it has exited by itself, or once
# "$STOP_WHEN <name>" is true (default: a request arrived; the app is stopped then), WAIT_SECONDS at most.
# Output: $WORK/<name>/app.log, exit code: $WORK/<name>/exit.
# APP_ARG=<text>: an argument for the app (private_crash). A shell in front of the app then writes down in $WORK/<name>/private-passed
# what it is about to pass on, so that a test for these texts can't pass because the app never had them.
# The app is stopped with SIGKILL, never SIGTERM: STOP_WHEN fires while the app is still starting up, and the apps' SIGTERM
# handler (upstream's, application.cpp) is not async-signal-safe: it can crash there, which makes a crash report of its own (a dump
# "kept" or a request too many), or deadlock. SIGKILL makes none. So STOP_WHEN must wait for everything the scenario checks: on
# disk or arrived, nothing that a clean exit would still write.
# A crashed app's crashpad_handler keeps running to upload the report; cleanup() and wait_handler_done() end it.
run_app()
{
    local name="$1" bin="$2"
    shift 2
    local home="$WORK/$name/home"
    rm -f "$WORK/$name/exit" # from an earlier run of the same scenario
    local start=("$bin")
    if [ -n "${APP_ARG:-}" ]; then
        # shellcheck disable=SC2016 # expanded by that shell
        start=(/bin/sh -c 'printf "%s\n" "$FFS_TEST_PRIVATE" "$3" ${HOME:+HOME} ${USER:+USER} ${LOGNAME:+LOGNAME} > "$1"; shift; exec "$@"' sh "$WORK/$name/private-passed" "$bin" "$APP_ARG")
    fi
    # crashpad_handler gets --database=<home>/.config/...: wait_handler_done() and cleanup() find it by that
    ( rc=0 # not "cmd; echo $?": set -e would end the subshell at a crashed app
      if [ "$OS" = Darwin ]; then # the window server is there: no Xvfb
          env -i PATH="$PATH" HOME="$home" LANG=en_US.UTF-8 ${FFS_CRASH_REPORT_DEBUG:+FFS_CRASH_REPORT_DEBUG=1} "$@" "${start[@]}" > "$WORK/$name/app.log" 2>&1 || rc=$?
      else
          "${RUN_AS[@]}" env -i PATH="$PATH" HOME="$home" XDG_CONFIG_HOME="$home/.config" LANG=C.UTF-8 NO_AT_BRIDGE=1 "$@" \
              xvfb-run -a -s "-screen 0 1280x1024x24" "${start[@]}" > "$WORK/$name/app.log" 2>&1 || rc=$?
      fi
      echo "$rc" > "$WORK/$name/exit" ) &
    local pid=$! i
    for (( i = 0; i < WAIT_SECONDS * 10; ++i )); do
        [ -f "$WORK/$name/exit" ] && break
        "${STOP_WHEN:-request_arrived}" "$name" && break
        sleep 0.1
    done
    if [ ! -f "$WORK/$name/exit" ]; then
        # still running (repeated: xvfb-run may not have started the app yet); xvfb-run ends after the app
        for (( i = 0; i < 100; ++i )); do
            kill_app "$bin${APP_ARG:+ $APP_ARG}"
            sleep 0.1
            [ -f "$WORK/$name/exit" ] && break
        done
    fi
    wait "$pid" 2>/dev/null || true
}
# kill_app <command line>: SIGKILL to the running app (see run_app), not to its crashpad_handler
kill_app() { pkill -KILL -x -f -- "$(sed 's/[][\\.*^$+?(){}|]/\\&/g' <<<"$1")" 2>/dev/null || true; }

# private_crash <name> <binary> <FFS_TEST_CRASH value>: run_app with texts in the environment and in an argument that must not be in the
# dump. The argument is a configuration file that doesn't exist: the app crashes before it opens it. USER and LOGNAME as in a user's session
private_crash()
{
    local ext=ffs_batch; [ "$2" != "$RTS" ] || ext=ffs_real
    rm -f "$WORK/$1/private-passed"
    APP_ARG="$WORK/$PRIVATE_FOLDER/job.$ext" run_app "$1" "$2" FFS_TEST_CRASH="$3" FFS_TEST_PRIVATE="$PRIVATE_VALUE" USER="$APP_USER" LOGNAME="$APP_USER"
}

# dump_clean <name>: the crash dump that arrived has neither the arguments nor the environment of the app, nor the host name. The user name may be
# in a stack in use and in the paths of the modules (README.md); the rule is described in check_minidump.py. Prints labels, kinds of memory and
# numbers only: on the self-hosted Mac a dump holds a person's data, so nothing else of it may get into a log or an artifact, on any runner
dump_clean()
{
    local platform=linux passed; [ "$OS" != Darwin ] || platform=macos
    passed="$(cat "$WORK/$1/private-passed" 2>/dev/null || true)"
    case "$passed" in
        "$PRIVATE_VALUE"$'\n'*"/$PRIVATE_FOLDER/"*$'\nHOME\nUSER\nLOGNAME') ;;
        *) echo "    FAILED: the app did not get the texts to look for"; return 1 ;;
    esac
    python3 -I "$HERE/check_minidump.py" --platform "$platform" "$(first_request "$1" minidump)/part-upload_file_minidump" \
        --user "$APP_USER" --host "$HOST_NAME" --host "${HOST_NAME%%.*}" --marker environment="$PRIVATE_VALUE" --marker argument="$PRIVATE_FOLDER" \
        --variable HOME --variable USER --variable LOGNAME 2>&1 | sed 's/^/    /'
}

request_arrived() { [ -n "$(ls "$WORK/$1/received" 2>/dev/null)" ]; }

# first_request <name> [kind]: folder of the first saved request (of that kind); a glob, not "ls | head" (SIGPIPE, see above)
first_request()
{
    local dirs=("$WORK/$1/received"/*"${2:+-$2}"/)
    echo "${dirs[0]}"
}

# wait_for_request <name> [count]: true once <count> (default 1) complete requests arrived (WAIT_SECONDS at most)
wait_for_request()
{
    local i files
    for (( i = 0; i < WAIT_SECONDS * 10; ++i )); do
        files=("$WORK/$1/received"/*/request.json)
        [ -e "${files[0]}" ] && [ "${#files[@]}" -ge "${2:-1}" ] && return 0
        sleep 0.1
    done
    return 1
}

# the report database of an app in a scenario, and what is kept there for a later consent (see crash_report_sentry.cpp)
database() { echo "$(cfg_dir "$WORK/$1/home")/CrashReports/$2"; }
consent_is() { [ "$(cat "$(database "$1" "$2")/user-consent" 2>/dev/null)" = "$3" ]; } # <name> <app> <0|1>
kept_reports() # <name> <app>: number of envelopes and crash dumps kept for a later consent
{
    local db; db="$(database "$1" "$2")"
    find "$db/cache" "$db/pending" -type f \( -name '*.envelope' -o -name '*.dmp' \) 2>/dev/null | wc -l
}

# No start on Linux may have an update check due: the main window would ask freefilesync.org, and once upstream has a newer
# release than these sources the "... is available!" dialog opens over it and takes the keyboard input meant for it. So every
# GlobalSettings.xml written here records a check made just now (as sync_test --write-global does for the Mac checks), which
# found this version: without a version the main window claims that a newer one is available.
LAST_CHECK="    <LastOnlineCheck>$(date +%s)</LastOnlineCheck>
    <LastOnlineVersion>$VERSION</LastOnlineVersion>"

# checked_only <file>: a GlobalSettings.xml with that update check and nothing else, for a start that would have no settings
checked_only()
{
    mkdir -p "$(dirname "$1")"
    printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<FreeFileSync XmlType="GLOBAL" XmlFormat="28">' \
        "$LAST_CHECK" '</FreeFileSync>' > "$1"
}

# settings <name> <true|false>: GlobalSettings.xml with this answer to the first-start notice. RealTimeSync needs Language
# and ColorTheme as well (it ignores a file without them); FreeFileSync takes defaults for the other settings. The welcome
# dialog counts as seen, so that no modal dialog is in the way of GUI driving.
settings()
{
    local dir; dir="$(cfg_dir "$WORK/$1/home")"
    mkdir -p "$dir"
    printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<FreeFileSync XmlType="GLOBAL" XmlFormat="28">' \
        '    <Language Code="en_US"/>' '    <ColorTheme Appearance="Default"/>' \
        "$LAST_CHECK" "    <WelcomeDialogVersion>$VERSION</WelcomeDialogVersion>" \
        "    <CrashReports Enabled=\"$2\"/>" '</FreeFileSync>' > "$dir/GlobalSettings.xml"
    [ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$1"
}

# wait_handler_done <name>: crashpad_handler of this scenario has exited (it writes, and maybe uploads, the report first)
wait_handler_done()
{
    local i
    for (( i = 0; i < WAIT_SECONDS * 10; ++i )); do
        pgrep -f -- "--database=$WORK/$1/" >/dev/null || return 0
        sleep 0.1
    done
    pkill -f -- "--database=$WORK/$1/" 2>/dev/null || true
    return 0
}

show_logs()
{
    [ ! -f "$WORK/$1/app-first-run.log" ] || sed 's/^/    first run: /' "$WORK/$1/app-first-run.log" | tail -40 >&2 || true
    [ ! -f "$WORK/$1/app-second-run.log" ] || sed 's/^/    second run: /' "$WORK/$1/app-second-run.log" | tail -40 >&2 || true
    sed 's/^/    app: /' "$WORK/$1/app.log" | tail -40 >&2 || true
    [ ! -f "$WORK/$1/exits" ] || echo "    exit codes of the runs: $(tr '\n' ' ' < "$WORK/$1/exits")" >&2
    if [ "$OS" = Darwin ]; then # where the reports went (or didn't): the report databases
        find "$(cfg_dir "$WORK/$1/home")/CrashReports" -maxdepth 3 2>/dev/null | sed 's/^/    db: /' >&2 || true
        # macOS's own crash reports of the scenario's app runs (expected ones included): GitHub's runners only, never on a
        # person's Mac (they hold machine details). ReportCrash writes them a few seconds after the crash
        if [ "${RUNNER_ENVIRONMENT:-}" = github-hosted ] && [ -f "$WORK/$1/start-marker" ]; then
            sleep 3
            local reports=()
            mapfile -t reports < <(find "$HOME/Library/Logs/DiagnosticReports" -newer "$WORK/$1/start-marker" \( -name 'FreeFileSync*.ips' -o -name 'RealTimeSync*.ips' \) 2>/dev/null)
            [ "${#reports[@]}" -eq 0 ] || python3 -I "$HERE/crash_summary.py" "${reports[@]}" | sed 's/^/    /' >&2 || true
        fi
    fi
}

#------------------------------------------------------------------------------------------------------------------------
# (a) crashes, with the user's consent
crash_test() # <name> <binary> <app tag> <FFS_TEST_CRASH value>
{
    local name="$1" bin="$2" app="$3" kind="$4"
    start_server "$name"
    local home; home="$(new_home "$name")"
    settings "$name" true
    private_crash "$name" "$bin" "$kind"
    if wait_for_request "$name"; then
        local forbid; mapfile -t forbid < <(forbidden "$home")
        if ! python3 -I "$HERE/check_report.py" crash "$(first_request "$name")" "$RELEASE_PREFIX" "$ENVIRONMENT" "$app" "${forbid[@]}"; then
            fail "$name: crash report of $app ($kind)"
        elif ! dump_clean "$name"; then
            fail "$name: crash report of $app ($kind): private texts in the dump"
        else
            pass "$name: crash report of $app ($kind) arrived and is clean"
        fi
    else
        show_logs "$name"
        fail "$name: no crash report of $app ($kind) within $WAIT_SECONDS s"
    fi
    wait_handler_done "$name"
    stop_server
}
# skipped <scenario...>: true (and says so) when crash capture is not available here (SENTRY_TEST_NO_CRASH_CAPTURE)
skipped()
{
    [ -n "${SENTRY_TEST_NO_CRASH_CAPTURE:-}" ] || return 1
    echo "== skipped: $*: $SENTRY_TEST_NO_CRASH_CAPTURE"
}
skipped a-segv a-segv-thread a-abort || {
crash_test a-segv  "$FFS" FreeFileSync segv
crash_test a-segv-thread "$FFS" FreeFileSync segv-thread # the main thread, whose stack has the arguments and the environment, is not the crashed one
crash_test a-abort "$RTS" RealTimeSync abort
}

# (b) internal error with paths in the message, with the user's consent
name=b-internal
start_server "$name"
home="$(new_home "$name")"
settings "$name" true
run_app "$name" "$FFS" FFS_TEST_CRASH=internal-error
if wait_for_request "$name"; then
    mapfile -t forbid < <(forbidden "$home")
    if python3 -I "$HERE/check_report.py" internal "$(first_request "$name")" "$RELEASE_PREFIX" "$ENVIRONMENT" FreeFileSync "${forbid[@]}"; then
        pass "$name: internal error arrived, scrubbed"
    else
        fail "$name: internal error report"
    fi
else
    show_logs "$name"
    fail "$name: no internal error report within $WAIT_SECONDS s"
fi
wait_handler_done "$name"
stop_server

# (c) turned off in GlobalSettings.xml: a real crash, nothing arrives, and the dump is not kept for later.
# macOS: sentry-native has no first-chance handler there, so the crash is not discarded in the process: the app dies by the
# signal (exit code 139) and Crashpad writes a dump, which the next start with "don't send" deletes (crash_report_sentry.cpp,
# markRevokedPeriod()): "nothing is kept" is checked after that start.
dump_count() { find "$(database "$1" "$2")" -name '*.dmp' 2>/dev/null | wc -l | tr -d ' '; } # <name> <app>
skipped c-setting-FreeFileSync c-setting-RealTimeSync ||
for app in FreeFileSync RealTimeSync; do
    name="c-setting-$app"
    bin="$FFS"; [ "$app" = RealTimeSync ] && bin="$RTS"
    start_server "$name"; new_home "$name" >/dev/null; settings "$name" false
    run_app "$name" "$bin" FFS_TEST_CRASH=segv
    wait_handler_done "$name"
    sleep 1 # the handler is gone, but let a request that is already in flight land
    rc="$(cat "$WORK/$name/exit" 2>/dev/null || echo none)"
    expectRc=1 # the crash handler discards the crash and ends the process with EXIT_FAILURE
    crashDumps=""
    if [ "$OS" = Darwin ]; then
        expectRc=139 # SIGSEGV
        crashDumps="$(dump_count "$name" "$app")" # without a dump, no_dumps would be true before the next start did anything
        no_dumps() { [ "$(dump_count "$1" "$app")" -eq 0 ]; }
        STOP_WHEN=no_dumps run_app "$name" "$bin" # the next start, still "don't send": deletes the dump
        wait_handler_done "$name"
        sleep 1
    fi
    dumps="$(dump_count "$name" "$app")"
    if [ "$rc" != "$expectRc" ]; then
        show_logs "$name"
        fail "$name: the app did not crash, or its crash was not discarded (exit code $rc, expected $expectRc)"
    elif [ "$crashDumps" = 0 ]; then
        show_logs "$name"
        fail "$name: the crash while turned off left no dump to test with"
    elif [ "$dumps" -ne 0 ]; then
        show_logs "$name"
        fail "$name: turned off, but a crash dump was kept ($dumps)"
    elif [ -n "$(ls "$WORK/$name/received")" ]; then
        fail "$name: turned off, but a report arrived: $(ls "$WORK/$name/received")"
    else
        pass "$name: turned off: crashed (exit code $rc), no dump kept, nothing arrived"
    fi
    stop_server
done

# (c) macOS: crash while turned off, then the answer changes to "send" before the next start: the dump of the revoked period is
# deleted before uploads are enabled, so nothing arrives, the database holds no report and the revoked period is over
if [ "$OS" = Darwin ]; then
    skipped c-revoked-then-send || {
    name=c-revoked-then-send
    start_server "$name"; new_home "$name" >/dev/null; settings "$name" false
    run_app "$name" "$FFS" FFS_TEST_CRASH=segv
    wait_handler_done "$name"
    crashDumps="$(dump_count "$name" FreeFileSync)"
    settings "$name" true
    # ...and "send" applied: the consent is recorded after uploads were enabled, else nothing could arrive anyway
    period_over() { [ "$(dump_count "$1" FreeFileSync)" -eq 0 ] && [ ! -e "$(database "$1" FreeFileSync)/revoked-period" ] && consent_is "$1" FreeFileSync 1; }
    STOP_WHEN=period_over run_app "$name" "$FFS"
    wait_handler_done "$name"
    sleep 2 # an upload, if one had been started, lands now
    reports="$(find "$(database "$name" FreeFileSync)" \( -name '*.dmp' -o -name '*.envelope' \) 2>/dev/null | wc -l | tr -d ' ')"
    if [ "$crashDumps" -eq 0 ]; then
        show_logs "$name"; fail "$name: the crash while turned off left no dump to test with"
    elif [ -n "$(ls "$WORK/$name/received")" ]; then
        fail "$name: a report of the revoked period arrived after \"send\": $(ls "$WORK/$name/received")"
    elif ! consent_is "$name" FreeFileSync 1; then
        show_logs "$name"; fail "$name: \"send\" was not applied"
    elif [ "$reports" -ne 0 ] || [ -e "$(database "$name" FreeFileSync)/revoked-period" ]; then
        show_logs "$name"; fail "$name: after \"send\": $reports reports left, or the revoked period still marked"
    else
        pass "$name: dump of the revoked period deleted before \"send\" applied, nothing arrived"
    fi
    stop_server
    }
fi

# (c) FFS_NO_CRASH_REPORT=1: no reporter at all, so FFS_TEST_CRASH is ignored: the app starts normally, nothing arrives
name=c-env
start_server "$name"
# start_check <binary> <screenshot name>: the platform's start check, with the environment of the caller
start_check()
{
    if [ "$OS" = Darwin ]; then
        WAIT_SECONDS=30 "$ROOT/.github/build/check-mac-app-starts.sh" "${1%/Contents/MacOS/*}" '^FreeFileSync [0-9.]+ ' "$WORK/$2.png"
    else
        # the check's HOME is empty: XDG_CONFIG_HOME, which the app prefers, gives it a config folder of the scenario's own
        checked_only "$WORK/$2/home/.config/FreeFileSync/GlobalSettings.xml"
        [ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$2"
        XDG_CONFIG_HOME="$WORK/$2/home/.config" WAIT_SECONDS=30 "$ROOT/.github/build/check-app-starts.sh" "$1" '^FreeFileSync [0-9.]+ '
    fi
}
if FFS_NO_CRASH_REPORT=1 FFS_TEST_CRASH=segv start_check "$FFS" "$name" > "$WORK/$name/check.log" 2>&1 &&
   [ -z "$(ls "$WORK/$name/received")" ]; then
    pass "$name: FFS_NO_CRASH_REPORT=1: starts normally, no test crash, nothing arrived"
else
    sed 's/^/    /' "$WORK/$name/check.log" >&2
    fail "$name: FFS_NO_CRASH_REPORT=1: the app did not start normally, or a report arrived"
fi
stop_server

# (f) not asked yet (no answer in GlobalSettings.xml, e.g. batch runs before the first GUI start): an internal error and a
# crash are kept, not sent; the next start with the answer "send" sends both, the answer "don't send" deletes them
kept_test() # <name> <answer: true|false>
{
    local name="$1" answer="$2"
    start_server "$name"
    new_home "$name" >/dev/null
    if [ "$OS" != Darwin ]; then # no answer to the notice stored, as without a file
        checked_only "$(cfg_dir "$WORK/$name/home")/GlobalSettings.xml"
        [ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$name"
    fi
    has_kept_envelope() { [ -n "$(find "$(database "$1" FreeFileSync)/cache" -name '*.envelope' 2>/dev/null)" ]; }
    STOP_WHEN=has_kept_envelope run_app "$name" "$FFS" FFS_TEST_CRASH=internal-error
    cp "$WORK/$name/app.log" "$WORK/$name/app-first-run.log" 2>/dev/null || true # for show_logs: the run before the crash
    echo "internal-error run: $(cat "$WORK/$name/exit" 2>/dev/null)" > "$WORK/$name/exits"
    private_crash "$name" "$FFS" segv
    cp "$WORK/$name/app.log" "$WORK/$name/app-second-run.log" 2>/dev/null || true
    echo "segv run: $(cat "$WORK/$name/exit" 2>/dev/null)" >> "$WORK/$name/exits"
    wait_handler_done "$name"
    local kept; kept="$(kept_reports "$name" FreeFileSync)"
    if [ -n "$(ls "$WORK/$name/received")" ]; then
        show_logs "$name"
        fail "$name: not asked yet, but a report arrived: $(ls "$WORK/$name/received")"; stop_server; return
    elif [ "$kept" -ne 2 ]; then
        show_logs "$name"
        fail "$name: not asked yet: expected 1 envelope and 1 crash dump kept, found $kept"; stop_server; return
    fi

    settings "$name" "$answer"
    if [ "$answer" = true ]; then
        run_app_bg_until_requests "$name" 2
    else
        no_kept_reports() { [ "$(kept_reports "$1" FreeFileSync)" -eq 0 ]; }
        STOP_WHEN=no_kept_reports run_app "$name" "$FFS"
        wait_handler_done "$name"
        sleep 1
        if [ -n "$(ls "$WORK/$name/received")" ]; then
            fail "$name: answer \"don't send\", but the kept reports arrived: $(ls "$WORK/$name/received")"
        elif [ "$(kept_reports "$name" FreeFileSync)" -ne 0 ]; then
            fail "$name: answer \"don't send\", but the kept reports were not deleted"
        else
            pass "$name: kept while not asked, deleted after \"don't send\", nothing arrived"
        fi
    fi
    stop_server
}
# kept reports sent on the next start with consent: one envelope (the internal error) and one minidump (the crash)
run_app_bg_until_requests() # <name> <count>
{
    local name="$1" count="$2"
    enough_requests() { local f=("$WORK/$1/received"/*/request.json); [ -e "${f[0]}" ] && [ "${#f[@]}" -ge "$count" ]; }
    STOP_WHEN=enough_requests run_app "$name" "$FFS"
    echo "send run: $(cat "$WORK/$name/exit" 2>/dev/null)" >> "$WORK/$name/exits"
    if wait_for_request "$name" "$count"; then
        local kinds; kinds="$(cd "$WORK/$name/received" && ls | sed 's/^[0-9]*-//' | sort | tr '\n' ' ')"
        local env_dir; env_dir="$(first_request "$name" envelope)"
        local dmp_dir; dmp_dir="$(first_request "$name" minidump)"
        local forbid; mapfile -t forbid < <(forbidden "$WORK/$name/home")
        if [ "$kinds" = "envelope minidump " ] &&
           python3 -I "$HERE/check_report.py" internal "$env_dir" "$RELEASE_PREFIX" "$ENVIRONMENT" FreeFileSync "${forbid[@]}" &&
           python3 -I "$HERE/check_report.py" crash "$dmp_dir" "$RELEASE_PREFIX" "$ENVIRONMENT" FreeFileSync "${forbid[@]}"; then
            if dump_clean "$name"; then pass "$name: kept while not asked, both sent after \"send\""
            else fail "$name: both sent after \"send\", but private texts in the dump"; fi
        else
            show_logs "$name"
            fail "$name: after \"send\": expected the kept envelope and minidump, got: $kinds"
        fi
    else
        show_logs "$name"
        fail "$name: after \"send\": the kept reports did not arrive within $WAIT_SECONDS s ($(ls "$WORK/$name/received" | tr '\n' ' '))"
    fi
    wait_handler_done "$name"
}
skipped f-kept-then-sent f-kept-then-deleted || {
kept_test f-kept-then-sent    true
kept_test f-kept-then-deleted false
}

# poll <seconds> <command...>: true once the command succeeds (every 0.1 s)
poll()
{
    local limit="$1" i
    shift
    for (( i = 0; i < limit * 10; ++i )); do
        "$@" && return 0
        sleep 0.1
    done
    return 1
}

# x_dump <tag>: for the scripts of in_x: what is on the X screen, as $OUT/<tag>.png and $OUT/<tag>.txt (also in x.log)
cat > "$WORK/x_dump.sh" <<'EOF'
x_dump()
{
    import -window root "$OUT/$1.png" 2>/dev/null
    {
        echo "focused window: $(xdotool getwindowfocus 2>&1) $(xdotool getwindowfocus getwindowname 2>&1)"
        local w
        for w in $(xdotool search --onlyvisible --name '' 2>/dev/null); do
            echo "== visible window $w: $(xdotool getwindowname "$w" 2>/dev/null)"
            xprop -id "$w" WM_CLASS WM_TRANSIENT_FOR _NET_WM_WINDOW_TYPE _NET_WM_STATE 2>&1
        done
        xwininfo -root -tree 2>&1
    } > "$OUT/$1.txt"
    echo "visible window titles ($1):"
    grep '^== visible window' "$OUT/$1.txt"
}
EOF
chmod 644 "$WORK/x_dump.sh"

# in_x <name> <script>: run a bash script as the app's user under its own Xvfb, with the scenario's HOME (for GUI driving)
in_x()
{
    local name="$1" script="$2" home="$WORK/$1/home"
    [ "${#RUN_AS[@]}" -eq 0 ] || chown nobody: "$script"
    "${RUN_AS[@]}" env -i PATH="$PATH" HOME="$home" XDG_CONFIG_HOME="$home/.config" LANG=C.UTF-8 NO_AT_BRIDGE=1 \
        FFS="$FFS" OUT="$WORK/$name" XDUMP="$WORK/x_dump.sh" xvfb-run -a -s "-screen 0 1280x1024x24" bash "$script" > "$WORK/$name/x.log" 2>&1 || true
}
keep_screenshot() { [ -z "${SCREENSHOT_DIR:-}" ] || { mkdir -p "$SCREENSHOT_DIR"; cp "$1" "$SCREENSHOT_DIR/"; }; }

# (g) RealTimeSync follows an answer stored while it runs (crash_report_init.h: the setting watch)
name=g-rts-follows
start_server "$name"; new_home "$name" >/dev/null; settings "$name" true
rts_running() { false; } # stopped by the checks below
( STOP_WHEN=rts_running WAIT_SECONDS=$(( WAIT_SECONDS + 30 )) run_app "$name" "$RTS" FFS_CRASH_REPORT_WATCH_MS=200 ) &
rtsRun=$!
if poll "$WAIT_SECONDS" consent_is "$name" RealTimeSync 1; then
    settings "$name" false # what FreeFileSync writes when the user answers "don't send"
    if poll 10 consent_is "$name" RealTimeSync 0; then
        pass "$name: RealTimeSync applied \"don't send\" stored while it ran"
    else
        fail "$name: RealTimeSync did not apply \"don't send\" stored while it ran"
    fi
else
    show_logs "$name"; fail "$name: RealTimeSync did not apply the stored \"send\" at start"
fi
kill_app "$RTS" # the answers it applied are on disk
wait "$rtsRun" 2>/dev/null || true
wait_handler_done "$name"
[ -z "$(ls "$WORK/$name/received")" ] || fail "$name: a report arrived: $(ls "$WORK/$name/received")"
stop_server

# (h) and (o) drive the GUI with xdotool under Xvfb: Linux only
if [ "$OS" = Darwin ]; then
    echo "== skipped on macOS: (h) two processes and (o) options dialog: they drive the GUI by keyboard with xdotool under Xvfb, which macOS lacks"
else
# (h) the answer given in a running FreeFileSync reaches a second process at once
name=h-two-processes
start_server "$name"
new_home "$name" >/dev/null
mkdir -p "$WORK/$name/home/.config/FreeFileSync"
printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<FreeFileSync XmlType="GLOBAL" XmlFormat="28">' \
    "$LAST_CHECK" "    <WelcomeDialogVersion>$VERSION</WelcomeDialogVersion>" '</FreeFileSync>' > "$WORK/$name/home/.config/FreeFileSync/GlobalSettings.xml"
[ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$name"
cat > "$WORK/$name/drive.sh" <<'EOF'
# A: first start without an answer => the notice; answer "don't send": focus the checkbox (shift+Tab), untick it, close
"$FFS" > "$OUT/a.log" 2>&1 &
a=$!
for i in $(seq 1 300); do w=$(xdotool search --onlyvisible --name '^Crash reports$' 2>/dev/null | head -n 1); [ -n "$w" ] && break; sleep 0.1; done
[ -n "$w" ] || { . "$XDUMP"; x_dump no-notice; echo "no notice"; kill $a; exit 0; }
xdotool windowactivate --sync "$w" 2>/dev/null; xdotool windowfocus --sync "$w"; sleep 0.5
xdotool key --window "$w" shift+Tab; sleep 0.2; xdotool key --window "$w" space; sleep 0.2
import -window root "$OUT/notice.png" 2>/dev/null
xdotool key --window "$w" Return
for i in $(seq 1 100); do grep -q 'CrashReports Enabled="false"' "$HOME/.config/FreeFileSync/GlobalSettings.xml" && break; sleep 0.1; done
grep -q 'CrashReports Enabled="false"' "$HOME/.config/FreeFileSync/GlobalSettings.xml" || { . "$XDUMP"; x_dump answer-not-stored; }
cp "$HOME/.config/FreeFileSync/GlobalSettings.xml" "$OUT/settings-after-answer.xml"
kill -0 $a 2>/dev/null && echo "A still running after the answer"
# B: started now, crashes
FFS_TEST_CRASH=segv "$FFS" > "$OUT/b.log" 2>&1; echo "B exit $?"
kill $a; wait $a
EOF
in_x "$name" "$WORK/$name/drive.sh"
wait_handler_done "$name"; sleep 1
cat "$WORK/$name/x.log" >&2
[ -f "$WORK/$name/notice.png" ] && keep_screenshot "$WORK/$name/notice.png"
if grep -q 'CrashReports Enabled="false"' "$WORK/$name/settings-after-answer.xml" 2>/dev/null &&
   grep -q "<WelcomeDialogVersion>$VERSION</WelcomeDialogVersion>" "$WORK/$name/settings-after-answer.xml" &&
   grep -q 'A still running after the answer' "$WORK/$name/x.log" && grep -q 'B exit 1$' "$WORK/$name/x.log" &&
   [ -z "$(ls "$WORK/$name/received")" ] && consent_is "$name" FreeFileSync 0; then
    pass "$name: \"don't send\" answered in a running FreeFileSync was stored at once (other settings kept); a second process crashed and sent nothing"
else
    fail "$name: answer in a running FreeFileSync not stored at once, or the second process sent a report: $(ls "$WORK/$name/received" | tr '\n' ' ')"
fi
# ...and a process without an answer of its own (another GlobalSettings.xml) next to a recorded "send"
settings "$name" true
send_recorded() { consent_is "$1" FreeFileSync 1; }
STOP_WHEN=send_recorded run_app "$name" "$FFS" # applies "send": the shared database records it
if consent_is "$name" FreeFileSync 1; then
    checked_only "$WORK/$name/other/GlobalSettings.xml"
    [ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$name"
    cat > "$WORK/$name/drive2.sh" <<'EOF'
FFS_TEST_CRASH=segv "$FFS" "$OUT/other/GlobalSettings.xml" > "$OUT/c.log" 2>&1; echo "C exit $?"
FFS_TEST_CRASH=internal-error timeout 5 "$FFS" "$OUT/other/GlobalSettings.xml" > "$OUT/d.log" 2>&1; echo "D exit $?"
EOF
    in_x "$name" "$WORK/$name/drive2.sh"
    wait_handler_done "$name"; sleep 1
    if consent_is "$name" FreeFileSync 1 && [ -z "$(ls "$WORK/$name/received")" ] && grep -q 'C exit 1$' "$WORK/$name/x.log"; then
        pass "$name: a process without an answer left the recorded \"send\" alone and sent nothing of its own"
    else
        cat "$WORK/$name/x.log" >&2
        fail "$name: a process without an answer changed the recorded consent ($(cat "$(database "$name" FreeFileSync)/user-consent")) or sent: $(ls "$WORK/$name/received" | tr '\n' ' ')"
    fi
else
    fail "$name: \"send\" was not recorded"
fi
stop_server

# (o) the options dialog shows the crash report checkbox: screenshot (Tools menu by keyboard: alt+t, then "o")
name=o-options
new_home "$name" >/dev/null; settings "$name" true
cat > "$WORK/$name/drive.sh" <<'EOF'
"$FFS" > "$OUT/a.log" 2>&1 &
a=$!
for i in $(seq 1 300); do w=$(xdotool search --onlyvisible --name '^FreeFileSync [0-9.]+ ' 2>/dev/null | head -n 1); [ -n "$w" ] && break; sleep 0.1; done
sleep 2; xdotool windowactivate --sync "$w" 2>/dev/null; xdotool windowfocus --sync "$w"; sleep 0.5
xdotool key --window "$w" alt+t; sleep 0.5
for i in $(seq 1 20); do o=$(xdotool search --onlyvisible --name '^Options$' 2>/dev/null | head -n 1); [ -n "$o" ] && break; xdotool key o; sleep 0.5; done
[ -n "$o" ] || { . "$XDUMP"; x_dump no-options-dialog; }
sleep 1; [ -n "$o" ] && import -window root "$OUT/options.png" 2>/dev/null && echo "options shown"
kill $a; wait $a
EOF
in_x "$name" "$WORK/$name/drive.sh"
if grep -q 'options shown' "$WORK/$name/x.log"; then
    keep_screenshot "$WORK/$name/options.png"
    pass "$name: options dialog screenshot${SCREENSHOT_DIR:+ in $SCREENSHOT_DIR}"
else
    cat "$WORK/$name/x.log" >&2
    fail "$name: could not open the options dialog"
fi

# ...and without an answer (no notice: FFS_NO_CRASH_REPORT=1), OK in the options dialog and a normal exit (File > Exit, which
# saves GlobalSettings.xml) store no consent: the checkbox shows unticked and the setting changes only if the user changes it
name=o-options-no-answer
new_home "$name" >/dev/null
mkdir -p "$WORK/$name/home/.config/FreeFileSync"
printf '%s\n' '<?xml version="1.0" encoding="utf-8"?>' '<FreeFileSync XmlType="GLOBAL" XmlFormat="28">' \
    "$LAST_CHECK" "    <WelcomeDialogVersion>$VERSION</WelcomeDialogVersion>" '</FreeFileSync>' > "$WORK/$name/home/.config/FreeFileSync/GlobalSettings.xml"
[ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$name"
cat > "$WORK/$name/drive.sh" <<'EOF'
FFS_NO_CRASH_REPORT=1 "$FFS" > "$OUT/a.log" 2>&1 &
a=$!
for i in $(seq 1 300); do w=$(xdotool search --onlyvisible --name '^FreeFileSync [0-9.]+ ' 2>/dev/null | head -n 1); [ -n "$w" ] && break; sleep 0.1; done
sleep 2; xdotool windowactivate --sync "$w" 2>/dev/null; xdotool windowfocus --sync "$w"; sleep 0.5
xdotool key --window "$w" alt+t; sleep 0.5
for i in $(seq 1 20); do o=$(xdotool search --onlyvisible --name '^Options$' 2>/dev/null | head -n 1); [ -n "$o" ] && break; xdotool key o; sleep 0.5; done
[ -n "$o" ] || { . "$XDUMP"; x_dump no-options-dialog; echo "no options dialog"; kill $a; exit 0; }
sleep 1; import -window root "$OUT/options-no-answer.png" 2>/dev/null
xdotool key --window "$o" Return; sleep 1
xdotool windowfocus --sync "$w"; xdotool key --window "$w" alt+f; sleep 0.5; xdotool key x # File > Exit
for i in $(seq 1 100); do kill -0 $a 2>/dev/null || break; sleep 0.1; done
if kill -0 $a 2>/dev/null; then . "$XDUMP"; x_dump no-exit; kill $a; else echo "exited normally"; fi
EOF
in_x "$name" "$WORK/$name/drive.sh"
cfgFile="$WORK/$name/home/.config/FreeFileSync/GlobalSettings.xml"
if grep -q 'exited normally' "$WORK/$name/x.log" && [ "$(grep -c . "$cfgFile")" -gt 10 ] && ! grep -q '<CrashReports' "$cfgFile"; then
    keep_screenshot "$WORK/$name/options-no-answer.png"
    pass "$name: OK in the options dialog without an answer stored no consent"
else
    cat "$WORK/$name/x.log" >&2
    fail "$name: OK in the options dialog without an answer stored a consent, or the app did not exit and save normally"
fi
fi

# (d) no crash handler: starts normally (main window, no error), reporting off, nothing arrives
name=d-no-handler
start_server "$name"
if [ "$OS" = Darwin ]; then # a copy of the bundle without the handler, signed again (ad hoc) since its content changed
    ditto "$BIN_DIR/FreeFileSync.app" "$WORK/$name/app/FreeFileSync.app"
    rm "$WORK/$name/app/FreeFileSync.app/Contents/MacOS/crashpad_handler"
    codesign --force --sign - --timestamp=none "$WORK/$name/app/FreeFileSync.app"
    noHandlerFfs="$WORK/$name/app/FreeFileSync.app/Contents/MacOS/FreeFileSync"
else
    mkdir -p "$WORK/$name/app/Bin"
    cp -a "$FFS" "$WORK/$name/app/Bin/"
    for lib in "$BIN_DIR"/*.so*; do # a package's bundled libraries ($ORIGIN rpath)
        [ -e "$lib" ] && cp -a "$lib" "$WORK/$name/app/Bin/"
    done
    ln -s "$RES_DIR" "$WORK/$name/app/Resources"
    [ "${#RUN_AS[@]}" -eq 0 ] || chown -R nobody: "$WORK/$name"
    noHandlerFfs="$WORK/$name/app/Bin/$(basename "$FFS")"
fi
if start_check "$noHandlerFfs" "$name" > "$WORK/$name/check.log" 2>&1; then
    if grep -q 'Crash reporting is off: Crash handler not found' "$WORK/$name/check.log" && [ -z "$(ls "$WORK/$name/received")" ]; then
        pass "$name: FreeFileSync starts without crashpad_handler, reporting off, nothing arrived"
    else
        sed 's/^/    /' "$WORK/$name/check.log" >&2
        fail "$name: no \"reporting is off\" note, or a report arrived"
    fi
else
    sed 's/^/    /' "$WORK/$name/check.log" >&2
    fail "$name: FreeFileSync does not start without crashpad_handler"
fi
stop_server

if [ "${#FAILED[@]}" -gt 0 ]; then
    echo "== sentry tests: ${#FAILED[@]} failed" >&2
    exit 1
fi
echo "== sentry tests: all passed"
