#!/bin/bash
# Helpers for the macOS CI jobs, above all for the owner's self-hosted runner (a person's own Mac, not a throwaway VM; see
# "Self-hosted macOS runner" in CONTRIBUTING.md). On GitHub's runners (RUNNER_ENVIRONMENT=github-hosted) every subcommand only
# reports, except "cache", which the workflows use on the self-hosted runner only.
#
#   mac-runner.sh setup <need>...      first step of every macOS job. Outputs (GITHUB_OUTPUT): self_hosted (yes/no), host_arch
#                                      (arm64/x86_64), run_arm64 and run_x86_64 (yes/no: binaries of that architecture run here),
#                                      gui (yes/no: a window server session, so apps can start), ccache (yes/no).
#                                      Self-hosted only: masks the user, host and computer names in the log; checks the tools of
#                                      each <need> and fails with one "brew install ..." line for everything missing (installs
#                                      nothing); fails below $FFS_CI_MIN_FREE_GB GB of free disk space (default 10 with the
#                                      "build" need, which may build the libraries, else 3); points
#                                      TMPDIR into $RUNNER_TEMP; sets the trash log the tests write (FFS_TEST_TRASH_LOG); restores
#                                      app preferences an earlier job's cleanup could not restore (or fails); saves what
#                                      "cleanup" restores.
#                                      Needs: bash (bash 4.4+), build (coreutils, flock, pkg-config, GNU make, cmake), timeout
#                                      (gtimeout), python3, ccache (optional), create-dmg (optional), disk-images (for jobs that
#                                      attach any: detaches images an earlier job left, then creates, attaches and detaches a tiny
#                                      one, each call with a time limit; fails if macOS doesn't manage that, see checkDiskImages)
#   mac-runner.sh require-gui          fails on the self-hosted runner if its jobs have no window server session (apps cannot start)
#   mac-runner.sh cache restore <key> <path>       self-hosted: a persistent cache folder next to the checkout
#   mac-runner.sh cache save <kind> <key> <path>   ($RUNNER_WORKSPACE/ffs-ci-cache); "restore" copies an entry to <path> (APFS
#                                      clones: instant, no extra space) and outputs hit=true/false (a copy that fails is a miss,
#                                      with a warning, and leaves nothing at <path>); "save" stores <path> under <key>
#                                      and keeps only the two most recently used entries of <kind> (entries unused for 14 days go
#                                      as well). Entries belong to the checkout's folder: a runner moved elsewhere, cache included,
#                                      misses. The output names keys only, never the entries' folders (see cacheEntry)
#   mac-runner.sh detach-image <image file>   any runner: detaches this image if it is attached, whether its volume is mounted or not
#                                      (after a failed or timed-out attach); succeeds if it is not attached
#   mac-runner.sh cleanup              last step of every macOS job (if: always(), so also after a failure or a cancellation).
#                                      Self-hosted: ends processes whose executable is in the checkout or $RUNNER_TEMP (resolved
#                                      paths, from lsof), restores the apps' preferences and saved window state as found (and
#                                      removes their ~/Library/Caches and HTTPStorages folders if setup found none), detaches disk
#                                      images that live there, deletes what the tests moved to the trash (from the trash log, each
#                                      path checked by trashItemOk), deletes crash reports of binaries from the checkout or
#                                      $RUNNER_TEMP, unregisters test app bundles from Launch Services, removes the build output,
#                                      evicts old cache entries. Each of these stages has a time limit and runs even if one
#                                      before it failed or ran out of time; failed stages are named at the end and fail the step. Idempotent: a second
#                                      cleanup in the same job (TMPDIR and setup's state already gone) succeeds and changes nothing
#   mac-runner.sh scrub <file>...      self-hosted: replaces the home folder, user, host and computer names in files about to be
#                                      uploaded as artifacts (build logs); a no-op on GitHub's runners
#   mac-runner.sh check-binaries <file>...   fails if a built binary contains a path in the home folder (any runner: on GitHub's
#                                      it is /Users/runner, on the self-hosted Mac the owner's), listing them with ~
#   mac-runner.sh self-test            tests the path checks, the trash validator (hostile inputs), the cache trimming (a path
#                                      with blanks) and failed restores, check-binaries with a home path full of sed's special
#                                      characters, cleanup run twice, with a failing stage and with an hdiutil that hangs in a
#                                      made-up job, preferences whose restore is slow or fails (fake "defaults", own home folder), the disk image check of setup (fake hdiutil only), and the disk image list
#                                      parsing, in temporary folders; touches nothing else
#
# Runs with macOS's bash 3.2: it has to work before Homebrew's bash is known to exist.
set -euo pipefail

selfHosted=no
[ "${RUNNER_ENVIRONMENT:-}" = self-hosted ] && selfHosted=yes
BUNDLE_IDS="${FFS_CI_BUNDLE_IDS:-io.github.cuong-tran.freefilesync io.github.cuong-tran.realtimesync}" # FreeFileSync/Source/mac_bundle.sh (FFS_CI_BUNDLE_IDS: for the self-test)
STATE_DIR="${RUNNER_TEMP:-/tmp}/ffs-ci-state" # what setup saved for cleanup (inside $RUNNER_TEMP, removed by cleanup)
# the owner's app preferences and window state while a job runs, and until a cleanup has really restored them: next to the checkout
# like the cache, because the runner empties $RUNNER_TEMP between jobs and actions/checkout cleans the checkout
OWNER_STATE="${RUNNER_WORKSPACE:-}/ffs-ci-owner-state"
SELF="$(cd "$(dirname "$0")" && pwd)/$(basename "$0")"
TIME_LIMIT="$(dirname "$SELF")/time-limit.pl" # <seconds> <command>...: exit code 124 if it ran out of time
CACHE_ROOT="${FFS_CI_CACHE:-${RUNNER_WORKSPACE:-$HOME}/ffs-ci-cache}"

output() { [ -z "${GITHUB_OUTPUT:-}" ] || echo "$1=$2" >> "$GITHUB_OUTPUT"; echo "$1=$2"; }
setenv() { [ -z "${GITHUB_ENV:-}" ] || echo "$1=$2" >> "$GITHUB_ENV"; }

# the private names of this machine: user (login and full name), host and computer names, at least 3 characters long
privateNames()
{
    local v
    for v in "$(id -un)" "$(id -F 2>/dev/null || true)" "$(hostname -s 2>/dev/null || true)" "$(hostname 2>/dev/null || true)" \
             "$(scutil --get ComputerName 2>/dev/null || true)" "$(scutil --get LocalHostName 2>/dev/null || true)"; do
        [ "${#v}" -lt 3 ] || echo "$v"
    done
}

# yes if this process has a window server session (a launchd job with SessionCreate has none, so no app can start)
windowServer()
{
    local r
    # (unwrapped first: the bridged NULL pointer itself is a truthy object)
    r="$(osascript -l JavaScript -e "ObjC.import('CoreGraphics');
        ObjC.deepUnwrap(ObjC.castRefToObject(\$.CGSessionCopyCurrentDictionary())) ? 'yes' : 'no'" 2>/dev/null || echo no)"
    [ "$r" = yes ] && echo yes || echo no
}

guiAdvice()
{
    echo "the runner's jobs have no window server session, so FreeFileSync and RealTimeSync cannot start: the runner runs as a" \
         "launch agent with SessionCreate=true (what svc.sh installs). Remedy on the Mac: in ~/Library/LaunchAgents/actions.runner.*.plist" \
         "delete the SessionCreate key (or set it to false), then restart the runner (./svc.sh stop && ./svc.sh start); or run it" \
         "with ./run.sh in a terminal of the logged-in session. Or set the repository variable MACOS_RUNNER=hosted."
}

cmd_setup()
{
    output self_hosted "$selfHosted"
    output host_arch "$(uname -m)"
    local a
    for a in arm64 x86_64; do
        if arch "-$a" /usr/bin/true 2>/dev/null; then output "run_$a" yes; else output "run_$a" no; fi
    done
    output gui "$(windowServer)"
    if command -v ccache >/dev/null; then output ccache yes; else output ccache no; fi
    [ "$selfHosted" = yes ] || return 0

    local name
    while IFS= read -r name; do echo "::add-mask::$name"; done < <(privateNames)

    [ -n "${RUNNER_WORKSPACE:-}" ] || { echo "mac-runner.sh setup: RUNNER_WORKSPACE not set" >&2; exit 2; }

    # tools: checked, never installed (this is the owner's Homebrew)
    local need missing="" optional="" prefix diskImages=no
    prefix="$(brew --prefix 2>/dev/null || echo /opt/homebrew)"
    for need in "$@"; do
        case "$need" in
            bash)
                local major minor # the bash on PATH, which "shell: bash" steps and the scripts' "#!/usr/bin/env bash" use
                read -r major minor <<< "$(bash -c 'echo "${BASH_VERSINFO[0]} ${BASH_VERSINFO[1]}"')"
                [ "$major" -gt 4 ] || { [ "$major" -eq 4 ] && [ "$minor" -ge 4 ]; } || missing="$missing bash" ;;
            build)
                [ -d "$prefix/opt/coreutils/libexec/gnubin" ] || missing="$missing coreutils"
                command -v flock >/dev/null || missing="$missing flock"
                command -v pkg-config >/dev/null || missing="$missing pkgconf"
                command -v gmake >/dev/null || missing="$missing make"
                command -v cmake >/dev/null || missing="$missing cmake" ;;
            timeout)    command -v gtimeout >/dev/null || missing="$missing coreutils" ;;
            python3)    command -v python3 >/dev/null || missing="$missing python" ;;
            ccache)     command -v ccache >/dev/null || optional="$optional ccache" ;;
            disk-images) diskImages=yes ;; # checked below
            create-dmg) command -v create-dmg >/dev/null || optional="$optional create-dmg" ;;
            *) echo "mac-runner.sh setup: unknown need $need" >&2; exit 2 ;;
        esac
    done
    if [ -n "$optional" ]; then
        echo "::notice::optional on this Mac, not installed:$optional (brew install$optional); the job works without"
    fi
    if [ -n "$missing" ]; then
        missing="$(tr ' ' '\n' <<< "$missing" | awk 'NF && !seen[$0]++' | tr '\n' ' ')"
        echo "::error::tools missing on the self-hosted Mac: ${missing% }. CI installs nothing there; install them once with: brew install ${missing% }"
        exit 1
    fi

    # disk space: a library build takes several GB (jobs with the "build" need), the tests and the DMG well under one
    local freeGb minGb=3
    case " $* " in (*" build "*) minGb=10 ;; esac
    minGb="${FFS_CI_MIN_FREE_GB:-$minGb}"
    freeGb="$(df -k "${GITHUB_WORKSPACE:-$PWD}" | awk 'NR == 2 { print int($4 / 1048576) }')"
    echo "free disk space: $freeGb GB"
    if [ "$freeGb" -lt "$minGb" ]; then
        echo "::error::only $freeGb GB free on the self-hosted Mac (the job needs about $minGb GB); free some space, or set the repository variable MACOS_RUNNER=hosted"
        exit 1
    fi

    # everything temporary inside $RUNNER_TEMP (the tests' folders and disk images), so that cleanup finds it. The scripts pass
    # mktemp a template under $TMPDIR: macOS 27's "mktemp -d" without one ignores TMPDIR (seen on the owner's Mac)
    mkdir -p "$RUNNER_TEMP/tmp" "$STATE_DIR"
    setenv TMPDIR "$RUNNER_TEMP/tmp"
    setenv FFS_TEST_TRASH_LOG "$STATE_DIR/trash.log"
    touch "$STATE_DIR/job-start"

    # what an earlier job's cleanup could not restore comes first: saving now would take the tests' preferences for the owner's
    local f
    rm -f "$STATE_DIR/owner-state-saved"
    for f in "$OWNER_STATE"/*.print "$OWNER_STATE"/*.data "$OWNER_STATE"/*.left; do # single files: what earlier versions of this script kept
        [ -e "$f" ] || [ -L "$f" ] || continue
        echo "::error::preferences of the owner that an earlier version of mac-runner.sh kept are still there; this version can't restore them, and" \
             "the job stops here, before it changes anything. Owner: see \"When preferences can't be restored\" in CONTRIBUTING.md"
        exit 1
    done
    if anyOwed && ! PREFERENCES_CALL_LIMIT=30 "$TIME_LIMIT" 300 "$SELF" __stage preferences; then
        echo "::error::the owner's app preferences, which the cleanup of an earlier job could not restore, can't be restored now either. They are" \
             "kept, and the job stops here, before it changes anything. Owner: see \"When preferences can't be restored\" in CONTRIBUTING.md"
        exit 1
    fi

    [ "$diskImages" = no ] || checkDiskImages || exit 1

    # the apps' preferences and saved window state, as found: cleanup puts them back (the start checks give the apps a fresh
    # HOME, but macOS keeps both per bundle id in the real home folder). What can't be saved, and
    # isn't known to be absent, stops the job before it starts an app: without a copy the tests' state would stay, and the next job
    # would save it as the owner's.
    local id d CALL_LIMIT="${SETUP_CALL_LIMIT:-30}" # (the variable is for the self-test)
    mkdir -p -m 700 "$OWNER_STATE"
    for id in $BUNDLE_IDS; do
        for d in plist savedState; do
            saveItem "$id" "$d" 2>/dev/null || { # (errors would show paths)
                echo "::error::the $d of $id could not be read and saved for cleanup: the job stops here, before it changes anything. Owner: see" \
                     "\"When preferences can't be restored\" in CONTRIBUTING.md"
                exit 1
            }
        done
        # what macOS keeps per bundle id beside them (seen on the owner's Mac): removed by cleanup only if setup found none
        for d in Caches HTTPStorages; do
            [ -e "$HOME/Library/$d/$id" ] || [ -L "$HOME/Library/$d/$id" ] || touch "$STATE_DIR/$id.$d.absent"
        done
    done
    touch "$STATE_DIR/owner-state-saved" # last: from here on what differs from the saved state is this job's work
    echo "self-hosted runner prepared: names masked, TMPDIR in \$RUNNER_TEMP, app preferences saved for cleanup"
}

# --- the owner's app preferences and saved window state ---
# An item is one of them for one bundle id: "plist" (the defaults domain) or "savedState" (the folder). $OWNER_STATE holds, for each
# item that is not known to be restored, a folder <id>.<item> (made complete and removed by renaming it, so it is never half there):
#   print      fingerprint of the owner's state ("absent": there was none)
#   data       the owner's state
#   left       fingerprint of the state the job left behind, if cleanup could take it
#   restored   it is restored, only the folder could not be removed
#   left-mode  (savedState) the folder's mode at that time; the fingerprints have no modes
#   mode       (savedState) mark: a folder the script may have made writable for the swap: "<inode> <mode it was given> <mode it had>"
# A kept item is a restore that is owed, and doubt resolves towards the owner's copy: a later job restores it unless the state in the
# home folder is known to be newer, i.e. there is a .left, and the state is neither that one nor empty. Whatever is not used is put
# aside (aside.*), never deleted, unless it is known to be the job's.
CALL_LIMIT="${PREFERENCES_CALL_LIMIT:-8}" # seconds for one "defaults" or "ditto" call: cleanup's; setup has more time (30)

owed() { [ -f "$OWNER_STATE/$1.$2/print" ] && [ ! -e "$OWNER_STATE/$1.$2/restored" ]; } # <id> <item>
anyOwed()
{
    local id
    for id in $BUNDLE_IDS; do if owed "$id" plist || owed "$id" savedState; then return 0; fi; done
    return 1
}

itemPrint() # <id> <item>: fingerprint of the state in the home folder, "absent" also for an empty one; fails if it can't be read
{
    local out dir="$HOME/Library/Saved Application State/$1.savedState"
    case "$2" in
        plist) # a domain that does not exist, or was deleted (then "defaults read" prints an empty dictionary), exports as an empty one
            out="$("$TIME_LIMIT" "$CALL_LIMIT" defaults export "$1" - 2>/dev/null)" && [ -n "$out" ] || return 1
            if grep -qx '<dict/>' <<< "$out"; then echo absent; return 0; fi # (not indented: the top level)
            printf '%s\n' "$out" | shasum -a 256 ;;
        savedState)
            if [ ! -e "$dir" ] && [ ! -L "$dir" ]; then echo absent; else dataPrint "$dir"; fi ;;
    esac
}

dataPrint() # <file or folder>: the fingerprint of a copy, the same as itemPrint's of its original
{
    local out
    if [ -d "$1" ]; then
        out="$(cd "$1" && find . | LC_ALL=C sort && find . -type l -exec readlink {} \; && # names and content, no times
               find . -type f -exec shasum -a 256 {} + | LC_ALL=C sort)" || return 1
    else
        out="$(cat "$1")" || return 1
    fi
    printf '%s\n' "$out" | shasum -a 256
}

removeKept() # <folder in $OWNER_STATE, or left by a swap>...: the copies in it have the modes of their originals, which may be read-only
{
    local d
    for d in "$@"; do
        if [ -d "$d" ] && [ ! -L "$d" ]; then # (-R follows no symlinks)
            [ "$(uname -s)" != Darwin ] || chmod -RN "$d" || true # an ACL that denies deleting was copied, too
            chmod -R u+rwX "$d" || true
        fi
        rm -rf "$d" || return 1
    done
}

folderMode() { perl -e '@s = stat $ARGV[0] or exit 1; printf "%o\n", $s[2] & 07777' "$1"; }

matchMode() # <data> <folder>: the folder gets the mode of the copy; nothing to do if one of them is missing
{
    local mode
    [ -d "$1" ] && [ -d "$2" ] && [ ! -L "$2" ] || return 0
    mode="$(folderMode "$1")" || return 1
    [ "$(folderMode "$2")" != "$mode" ] || return 0
    chmod "$mode" "$2" && [ "$(folderMode "$2")" = "$mode" ]
}

folderId() { perl -e '@s = stat $ARGV[0] or exit 1; printf "%s %o\n", $s[1], $s[2] & 07777' "$1"; } # inode and mode

undoMode() # <folder> <mark>: gives the folder the mode it had before moveFolder changed it, unless it is another folder or has another mode by now
{
    local inode="" given="" had=""
    [ -e "$2" ] || return 0
    read -r inode given had < "$2" || true
    if [ -n "$had" ] && [ -d "$1" ] && [ ! -L "$1" ] && [ "$(folderId "$1")" = "$inode $given" ]; then chmod "$had" "$1" || return 1; fi
    rm "$2"
}

copyItem() # <id> <item> <target>: copies the state in the home folder and prints its fingerprint; fails if the copy is not the same
{
    local print
    print="$(itemPrint "$1" "$2")" || return 1
    if [ "$print" != absent ]; then
        case "$2" in
            plist)      "$TIME_LIMIT" "$CALL_LIMIT" defaults export "$1" - > "$3" || return 1 ;;
            savedState)
                "$TIME_LIMIT" "$CALL_LIMIT" ditto "$HOME/Library/Saved Application State/$1.savedState" "$3" || return 1
                matchMode "$HOME/Library/Saved Application State/$1.savedState" "$3" || return 1 ;; # (ditto may drop a sticky or setuid bit)
        esac
        [ "$(dataPrint "$3")" = "$print" ] || return 1 # (e.g. a full disk)
    fi
    echo "$print"
}

saveItem() # <id> <item>
{
    local f="$OWNER_STATE/$1.$2" print out try
    if [ "$2" = plist ] && ! out="$("$TIME_LIMIT" "$CALL_LIMIT" defaults read "$1" 2>&1 > /dev/null)"; then
        case "$out" in (*"does not exist"*|*"' not found"*) ;; (*) return 1 ;; esac # an error must not pass for "there are none"; (macOS 27: the latter)
    fi
    for try in 1 2 3; do # (an app of the owner's may be changing it just now)
        [ "$try" = 1 ] || sleep 1
        removeKept "$f" "$f.new" "$f.done" && mkdir "$f.new" || return 1
        if print="$(copyItem "$1" "$2" "$f.new/data")"; then
            echo "$print" > "$f.new/print" && [ "$(cat "$f.new/print")" = "$print" ] && mv "$f.new" "$f"
            return
        fi
    done
    removeKept "$f.new"
    return 1
}

noteLeft() # <id> <item>: notes the state the job left behind. If that fails, a later job restores the item without comparing
{
    local f="$OWNER_STATE/$1.$2" now
    owed "$1" "$2" || return 0
    chmod u+rwx "$f" || true
    rm -rf "$f/left" "$f/left-mode"
    if [ "$2" = savedState ]; then folderMode "$HOME/Library/Saved Application State/$1.savedState" > "$f/left-mode" || rm -f "$f/left-mode"; fi
    now="$(itemPrint "$1" "$2")" && echo "$now" > "$f/part" && mv "$f/part" "$f/left" ||
        echo "cleanup: the $2 of $1 the job left behind could not be noted"
}

RESTORED="" # by restoreItem: newer (the current state stays), restored (and read back), unchanged
restoreItem() # <id> <item> <yes: this job saved it, so what is there now is the job's; no: from an earlier job>
{
    local f="$OWNER_STATE/$1.$2" now="" want left="" ok=yes dir="$HOME/Library/Saved Application State/$1.savedState"
    owed "$1" "$2" || return 0
    RESTORED=unchanged
    chmod u+rwx "$f" || true
    want="$(cat "$f/print")" || return 1
    [ "$want" = absent ] || [ "$(dataPrint "$f/data")" = "$want" ] || return 1 # a damaged copy: nothing is done with it
    if [ "$2" = savedState ]; then # a swap (below) that was interrupted
        undoMode "$dir" "$f/mode" || return 1 # before anything decides that the folder stays
        # .ffs-ci-old is the job's state, or was put aside before the swap: not needed, also if there is no folder now
        removeKept "$dir.ffs-ci-old" "$dir.ffs-ci-new" || return 1
    fi
    left="$(grep -xE 'absent|[0-9a-f]{64}  -' "$f/left" 2>/dev/null)" || left=""
    if [ "$3" = yes ]; then
        now="$left" # just noted; empty: unknown, but the job's all the same
    else
        now="$(itemPrint "$1" "$2")" || return 1 # nothing is overwritten that can't be put aside: the copy is kept, the next job tries again
        if [ "$now" != "$want" ] && [ "$now" != absent ] && [ "$now" != "$left" ]; then
            if [ -n "$left" ]; then
                putAside "$1" "$2" saved || return 1
                RESTORED=newer
                echo "::warning::the $2 of $1 has changed since the cleanup of an earlier job could not restore it (the owner used the app?): it stays" \
                     "as it is, and the older copy is put aside. Owner: see \"When preferences can't be restored\" in CONTRIBUTING.md"
                return 0
            fi
            putAside "$1" "$2" found || return 1
            echo "::warning::the $2 of $1 saved by an earlier job is restored now, because that job's cleanup did not get to it; the one found, probably the" \
                 "tests', is put aside. Owner: see \"When preferences can't be restored\" in CONTRIBUTING.md"
        fi
    fi
    if [ "$now" != "$want" ]; then
        case "$2" in
            plist)      restorePlist "$1" "$now" "$want" || ok=no ;;
            savedState)
                restoreWindows "$f/data" "$dir" "$want" "$f/mode" || ok=no
                undoMode "$dir" "$f/mode" || ok=no # also after a failure
                [ "$ok" = no ] || [ "$want" = absent ] || [ "$(folderMode "$dir")" = "$(folderMode "$f/data")" ] || ok=no ;;
        esac
        # whatever the commands said: "defaults" ends with 0 even if a write was refused (locked file, full disk)
        if [ "$ok" = no ] || [ "$(itemPrint "$1" "$2")" != "$want" ]; then noteLeft "$1" "$2"; return 1; fi
        RESTORED=restored
    elif [ "$2" = savedState ] && [ "$want" != absent ] && [ "$(folderMode "$dir")" != "$(folderMode "$f/data")" ]; then # only the mode differs
        if [ "$3" != yes ] && [ -s "$f/left-mode" ] && [ "$(folderMode "$dir")" != "$(cat "$f/left-mode")" ]; then # not the job's: the owner changed it
            putAside "$1" "$2" saved || return 1
            RESTORED=newer
            return 0
        fi
        matchMode "$f/data" "$dir" || return 1
        RESTORED=restored
    fi
    if ! { removeKept "$f.done" && mv "$f" "$f.done"; }; then # the mark keeps a later job from restoring it again, over the owner's changes
        touch "$f/restored" || return 1
        return 0
    fi
    removeKept "$f.done" || true # (else the next setup tries again)
}

restoreWindows() # <data> <folder> <want> <mark>: copied next to it, checked, then swapped: never half a state. The caller calls undoMode
{
    if [ "$3" != absent ]; then
        "$TIME_LIMIT" "$CALL_LIMIT" ditto "$1" "$2.ffs-ci-new" && [ "$(dataPrint "$2.ffs-ci-new")" = "$3" ] && matchMode "$1" "$2.ffs-ci-new" || return 1
    fi
    if [ -e "$2" ] || [ -L "$2" ]; then moveFolder "$2" "$2.ffs-ci-old" "$4" || return 1; fi
    if [ "$3" != absent ]; then moveFolder "$2.ffs-ci-new" "$2" "$4" || return 1; fi
    removeKept "$2.ffs-ci-old"
}

# On macOS 15 (not on 27) renaming a folder needs write permission for the folder itself, even within the same parent: the kernel asks for
# "add subdirectory" on it for every rename (xnu, vn_authorize_renamex_with_paths). So a read-only one is made writable first, and
# <mark> notes that before, so that the folder gets its mode back whatever happens in between: at the end of the swap, or in a later job
moveFolder() # <from> <to> <mark>
{
    local had
    if [ -d "$1" ] && [ ! -L "$1" ] && [ ! -w "$1" ]; then
        had="$(folderMode "$1")" && printf '%s %o %s\n' "$(perl -e 'print((stat $ARGV[0])[1])' "$1")" "$((0$had | 0700))" "$had" > "$3" && chmod u+rwx "$1" || return 1
    fi
    mv "$1" "$2"
}

# Deleted first, because "defaults import" only adds and replaces keys. The other order (import, then delete the surplus keys one by one)
# would leave mixtures behind when it is interrupted, which no later job could tell from the owner's changes; this one leaves the job's
# state, none, or the owner's, and a later job knows what to do with each. If deleting fails, the import is done all the same
restorePlist() # <id> <now> <want>; the caller checks the result
{
    local f="$OWNER_STATE/$1.plist"
    if [ "$2" != absent ]; then
        "$TIME_LIMIT" "$CALL_LIMIT" defaults delete "$1" > /dev/null 2>&1 || true
        # not deleted: a mixture follows, neither the noted state nor the owner's work
        [ "$3" = absent ] || [ "$(itemPrint "$1" plist)" = absent ] || rm -rf "$f/left" || return 1
    fi
    [ "$3" = absent ] || "$TIME_LIMIT" "$CALL_LIMIT" defaults import "$1" "$f/data" > /dev/null 2>&1 || true
}

putAside() # <id> <item> <saved: the kept copy; found: the state in the home folder>
{
    local aside now n=1
    now="$(date +%Y%m%d-%H%M%S)"
    aside="$OWNER_STATE/aside.$now.$1.$2.$3"
    while [ -e "$aside" ] || [ -L "$aside" ]; do n=$((n + 1)); aside="$OWNER_STATE/aside.$now-$n.$1.$2.$3"; done # several in one second
    if [ "$3" = saved ]; then mv "$OWNER_STATE/$1.$2" "$aside"; return; fi # as a whole
    mkdir "$aside" || return 1
    copyItem "$1" "$2" "$aside/data" > /dev/null || { removeKept "$aside"; return 1; }
}

cmd_require_gui()
{
    if [ "$(windowServer)" = yes ]; then return 0; fi
    if [ "$selfHosted" = yes ]; then echo "::error::$(guiAdvice)"; exit 1; fi
    echo "::warning::no window server session on this runner"
}

# The cache functions check every step themselves (|| return 1) instead of relying on set -e: a caller may run them inside
# "if" or "||", where bash ignores set -e in the whole function body, so a failed copy would otherwise pass silently.

# cacheSalt: a random value that exists only in the cache folder (.salt, readable by this user only), made on first use. NEVER
# print it
cacheSalt()
{
    local file="$CACHE_ROOT/.salt" tmp salt
    if ! readSalt "$file" > /dev/null; then # none yet, or damaged: then the entries made with it are lost, that is all
        mkdir -p "$CACHE_ROOT" || return 1
        tmp="$(mktemp "$CACHE_ROOT/.tmp.salt.XXXXXX")" || return 1 # (mode 0600)
        salt="$(head -c 32 /dev/urandom | od -An -v -tx1 | tr -d ' \n')" || salt=""
        # a link, not a move: it fails if another process has made the file meanwhile, and then that one's salt is used by both
        if ! echo "$salt" > "$tmp" || ! readSalt "$tmp" > /dev/null; then rm -f "$tmp"; return 1; fi
        # only a damaged file is removed, never one that has just appeared: that is another process's valid salt. (What remains: two
        # processes that find the same damaged file at the same moment may end with different salts, which costs one more miss)
        [ ! -e "$file" ] || readSalt "$file" > /dev/null || rm -f "$file"
        ln "$tmp" "$file" 2>/dev/null || true
        rm -f "$tmp"
    fi
    chmod 600 "$file" || return 1 # also a file that was there with looser permissions
    readSalt "$file"
}
readSalt() { local salt; salt="$(cat "$1" 2>/dev/null)" && [[ "$salt" =~ ^[0-9a-f]{64}$ ]] && echo "$salt"; } # <file>: 1 if there is no valid salt in it

# cacheEntry <key>: the entry's folder, "<key>.<hash of the checkout's resolved folder>"; 1 if there is no hash, never a name
# without one. The libraries contain the absolute path they were built for (wx-config, *.pc, *.la), so an entry is of no use to a
# checkout elsewhere (the runner's folder was moved or renamed). Salted: the logs are public, and a plain hash of a path that is
# standard except for the user name would confirm a guessed name. The hash isn't printed anyway (hideEntryNames)
cacheEntry()
{
    local folder salt hash
    folder="$(cd -P -- "${GITHUB_WORKSPACE:-$PWD}" 2>/dev/null && pwd -P)" && [ -n "$folder" ] || return 1
    salt="$(cacheSalt)" && [ -n "$salt" ] || return 1
    hash="$(printf '%s\n%s\n' "$salt" "$folder" | shasum -a 256 2>/dev/null | cut -d' ' -f1)" || return 1
    [[ "$hash" =~ ^[0-9a-f]{64}$ ]] || return 1
    echo "$CACHE_ROOT/$1.${hash:0:16}"
}

# filter for everything the cache functions and their commands (cp, rm, ...) print: entry names without their hash. The second
# expression is for entries saved by the first version, "<key>-<8 digits>", whose hash had no salt
hideEntryNames() { LC_ALL=C sed -E -e 's/\.[0-9a-f]{16}([^0-9a-f]|$)/\1/g' -e 's/(-fpm)-[0-9a-f]{8}([^0-9a-f]|$)/\1\2/g'; }

# cacheRestore <key> <path>: 0 if the entry was copied to <path> completely, 1 on a miss or a failed copy (then <path> is gone:
# never a partial prefix that a skipped library build would use)
cacheRestore()
{
    local key="$1" path="$2" entry
    entry="$(cacheEntry "$key")" || { echo "::warning::local cache: no entry name for $key (no hash of the checkout's folder): treated as a miss"; return 1; }
    if [ ! -f "$entry/.complete" ]; then
        echo "local cache miss: $key"
        return 1
    fi
    if ! { rm -rf "$path" && mkdir -p "$(dirname "$path")" &&
           { cp -Rc "$entry/data" "$path" 2>/dev/null || { rm -rf "$path" && cp -R "$entry/data" "$path"; }; }; }; then # -c: APFS clones
        rm -rf "$path" || true
        echo "::warning::local cache: restoring $key failed (disk full? unreadable file?): treated as a miss"
        return 1
    fi
    touch "$entry/.complete" || echo "::warning::local cache: could not mark $key as used"
    echo "local cache hit: $key"
}

# cacheSave <kind> <key> <path>: 1 if the entry could not be stored (nothing partial is left: an entry counts only with
# .complete, which is written last)
cacheSave()
{
    local kind="$1" key="$2" path="$3"
    local entry tmp="$CACHE_ROOT/.tmp.$$"
    [ -d "$path" ] || { echo "nothing to cache at $path"; return 0; }
    entry="$(cacheEntry "$key")" || { echo "::warning::local cache: no entry name for $key (no hash of the checkout's folder): not saved"; return 1; }
    if [ ! -f "$entry/.complete" ]; then
        if ! { rm -rf "$tmp" && mkdir -p "$tmp" &&
               { cp -Rc "$path" "$tmp/data" 2>/dev/null || { rm -rf "$tmp/data" && cp -R "$path" "$tmp/data"; }; } &&
               echo "$kind" > "$tmp/.kind" && touch "$tmp/.complete" && rm -rf "$entry" && mv "$tmp" "$entry"; }; then
            rm -rf "$tmp" || true
            echo "::warning::local cache: saving $key failed (disk full?)"
            return 1
        fi
        echo "local cache saved: $key ($(du -sh "$entry" | cut -f1))"
    fi
    # the two most recently used entries of this kind stay (line by line: the work folder path may contain blanks)
    local e n=0
    while IFS= read -r e; do
        e="${e%/.complete}"
        [ "$(cat "$e/.kind" 2>/dev/null)" = "$kind" ] || continue
        n=$((n + 1))
        if [ "$n" -gt 2 ]; then
            echo "local cache: evicting $(basename "$e")"
            rm -rf "$e" || { echo "::warning::local cache: could not evict $(basename "$e")"; return 1; }
        fi
    done < <(ls -td "$CACHE_ROOT"/*/.complete 2>/dev/null || true) # (no entry at all: nothing to trim)
}

cmd_cache()
{
    [ "$selfHosted" = yes ] || { echo "mac-runner.sh cache: self-hosted runner only" >&2; exit 2; }
    case "${1:-}" in
        restore) { if cacheRestore "$2" "$3"; then output hit true; else output hit false; fi; } 2>&1 | hideEntryNames ;;
        save)    { cacheSave "$2" "$3" "$4" || exit 1; } 2>&1 | hideEntryNames ;; # (pipefail: a failed save fails the command)
        *) echo "usage: mac-runner.sh cache restore <key> <path> | save <kind> <key> <path>" >&2; exit 2 ;;
    esac
}

# the folders of this job: the checkout and $RUNNER_TEMP, each as given and resolved (pwd -P: /private/..., a symlinked work
# folder), one per line, without a trailing slash; ROOTS holds them during cleanup
ourRoots()
{
    local r
    for r in "$@"; do
        [ -n "$r" ] || continue
        r="${r%/}"
        echo "$r"
        (cd -P -- "$r" 2>/dev/null && pwd -P) || true
    done | awk 'NF && !seen[$0]++'
}
ROOTS="${ROOTS:-}" # (a cleanup stage gets it from runStage)

ourPath() # <path>: true if it is inside one of $ROOTS
{
    local r
    while IFS= read -r r; do
        [ -n "$r" ] || continue
        case "$1" in ("$r"/*) return 0 ;; esac
    done <<< "$ROOTS"
    return 1
}

# pids of this user's processes whose executable or command path is inside $ROOTS: the executable is the first "txt" file lsof
# lists for a process (resolved, whatever path the program was started by; later "txt" entries are libraries and other mapped
# files, which don't count: e.g. Spotlight's indexer may map a file of the checkout), the command path is what ps shows (the
# path as started: absolute, as the workflows start the apps). Never this script, its parent or the cleanup it is a stage of.
ourPids()
{
    {
        local line pid="" first=no p exe
        # (a limit: lsof may block on a stuck volume; what ps shows below is then all there is, enough for apps started by path)
        { "$TIME_LIMIT" 6 lsof -a -u "$(id -u)" -d txt -Fpn 2>/dev/null ||
              { [ $? -ne 124 ] || echo "::warning::cleanup: lsof did not answer within 6 s: only processes started by their path are looked for" >&2; }; } | while IFS= read -r line; do
            case "$line" in
                (p*) pid="${line#p}" first=yes ;;
                (n*) if [ "$first" = yes ] && ourPath "${line#n}"; then echo "$pid"; fi; first=no ;;
            esac
        done
        ps -x -o pid=,comm= | while read -r p exe; do if ourPath "$exe"; then echo "$p"; fi; done
    } | awk -v self=$$ -v parent=$PPID -v cleanup="${CLEANUP_PID:-0}" 'NF && $1 != self && $1 != parent && $1 != cleanup && !seen[$1]++'
}

# trashItemOk <path>: true only for <home>/.Trash/<name> or <mount point>/.Trashes/<uid>/<name>, where <name> is one path component
# starting with "zen_test " or "sync_test " (the tests' prefixes), the path has no "." or ".." components or "//", the trash
# folders are no symlinks, <home> resolves to this user's home folder ($FFS_CI_TRASH_HOME for the self-test) and <mount point> is
# one. Strict on purpose: cleanup runs rm -rf on what passes, on a person's machine. (No cd into the trash: without Full Disk
# Access that may be refused.)
trashItemOk()
{
    local p="$1" name parent top home uid mount
    case "$p" in (/*) ;; (*) return 1 ;; esac
    case "$p/" in (*/./*|*/../*|*//*) return 1 ;; esac
    case "$p" in (*"
"*) return 1 ;; esac
    name="${p##*/}" parent="${p%/*}"
    case "$name" in ("zen_test "?*|"sync_test "?*) ;; (*) return 1 ;; esac
    uid="$(id -u)"
    home="$(cd -P -- "${FFS_CI_TRASH_HOME:-$HOME}" 2>/dev/null && pwd -P)" || return 1
    case "$parent" in
        (*/.Trash)
            top="${parent%/.Trash}"
            [ -n "$top" ] && [ -d "$parent" ] && [ ! -L "$parent" ] || return 1
            [ "$(cd -P -- "$top" 2>/dev/null && pwd -P)" = "$home" ] || return 1 ;;
        (*/.Trashes/"$uid")
            top="${parent%/.Trashes/$uid}"
            [ -n "$top" ] || top=/
            [ -d "$parent" ] && [ ! -L "$parent" ] && [ ! -L "${parent%/*}" ] || return 1
            top="$(cd -P -- "$top" 2>/dev/null && pwd -P)" || return 1
            # the mount point of the volume the folder is on: the last field(s) of "df -P" (they may contain blanks)
            mount="$(df -P "$top" 2>/dev/null | awk 'NR == 2 { for (i = 6; i <= NF; ++i) printf "%s%s", $i, (i < NF ? " " : "") }')"
            [ -n "$mount" ] && [ "$mount" = "$top" ] || return 1 ;;
        (*) return 1 ;;
    esac
    return 0
}

# attachedImages <hdiutil info -plist file>: the whole-disk device (e.g. /dev/disk5) of each attached image whose image file is
# inside $ROOTS or is $ONLY_IMAGE; fails if the file can't be read as a property list (read with PlistBuddy: always there, unlike python3)
ONLY_IMAGE=""
attachedImages()
{
    local f="$1" buddy=/usr/libexec/PlistBuddy i=0 j path dev best
    "$buddy" -c 'Print :' "$f" >/dev/null 2>&1 || return 1
    while "$buddy" -c "Print :images:$i" "$f" >/dev/null 2>&1; do
        path="$("$buddy" -c "Print :images:$i:image-path" "$f" 2>/dev/null || true)"
        if [ -n "$path" ] && { [ "$path" = "$ONLY_IMAGE" ] || ourPath "$path"; }; then
            j=0 best=""
            while dev="$("$buddy" -c "Print :images:$i:system-entities:$j:dev-entry" "$f" 2>/dev/null)"; do
                if [ -z "$best" ] || [ "${#dev}" -lt "${#best}" ]; then best="$dev"; fi # /dev/disk5, not /dev/disk5s1
                j=$((j + 1))
            done
            [ -z "$best" ] || echo "$best"
        fi
        i=$((i + 1))
    done
}

# detachImages <message prefix>: detaches the images attachedImages lists. A list that can't be had or read is an error, not
# "0 detached". Every hdiutil call has a time limit; after a detach that ran out of time the rest is not tried. Sets
# DETACHED. (The list goes to a file in $RUNNER_TEMP itself, not under TMPDIR, which an earlier cleanup may have removed)
DETACHED=0
detachImages()
{
    local dev devs info rc failed=0 timeouts=0 dir="${RUNNER_TEMP:-${TMPDIR:-/tmp}}"
    DETACHED=0
    info="$(mktemp "${dir%/}/ffs-hdiutil-info.XXXXXX")" || return 1
    rc=0; "$TIME_LIMIT" 10 hdiutil info -plist > "$info" || rc=$?
    if [ "$rc" -ne 0 ]; then rm -f "$info"; echo "::warning::$1hdiutil info failed (exit code $rc; 124: no answer): disk images of this job not checked"; return 1; fi
    rc=0; devs="$(attachedImages "$info")" || rc=$?
    rm -f "$info"
    if [ "$rc" -ne 0 ]; then echo "::warning::$1hdiutil's image list could not be read: disk images of this job not checked"; return 1; fi
    while IFS= read -r dev; do
        [ -n "$dev" ] || continue
        if [ "$timeouts" -ge 1 ]; then echo "::warning::$1$dev not detached either (not tried)"; continue; fi
        rc=0; "$TIME_LIMIT" 20 hdiutil detach -force "$dev" > /dev/null 2>&1 || rc=$?
        case "$rc" in
            0)   DETACHED=$((DETACHED + 1)) ;;
            124) echo "::warning::$1could not detach $dev: hdiutil did not answer within 20 s"; failed=1 timeouts=$((timeouts + 1)) ;;
            *)   echo "::warning::$1could not detach $dev (exit code $rc)"; failed=1 ;;
        esac
    done <<< "$devs"
    echo "$1$DETACHED disk image(s) detached"
    return "$failed"
}

# setup's "disk-images": does attaching and detaching work at all? (On 2026-12-27 it hung for two hours on the owner's Mac, and every
# job ran into time limits one by one.) Images an earlier job left are detached first: if that works, the job can go on
checkDiskImages()
{
    local dir step rc start=$SECONDS limit=30 # (12 s for all three calls seen on a healthy Mac)
    diskImageError()
    {
        echo "::error::disk images don't work on the self-hosted Mac: $1. The job stops here because its tests need them. Owner: see" \
             "\"When disk images hang\" in CONTRIBUTING.md (what to look at while it lasts; a restart of the Mac may be needed), or set the" \
             "repository variable MACOS_RUNNER=hosted"
    }
    ROOTS="$(ourRoots "${GITHUB_WORKSPACE:-}" "$RUNNER_TEMP")"
    detachImages "disk images of earlier jobs: " || { diskImageError "an image an earlier job left can't be detached, or the list of images can't be had (see the warning above)"; return 1; }
    [ "$DETACHED" -eq 0 ] || echo "::warning::$DETACHED disk image(s) of an earlier job were still attached (its cleanup did not finish?); detached now"

    dir="$(mktemp -d "${RUNNER_TEMP%/}/ffs-disk-image-trial.XXXXXX")" && mkdir "$dir/mnt" || return 1
    for step in create attach detach; do
        case "$step" in
            create) set -- -size 4m -fs HFS+ -volname FFSTRIAL "$dir/trial.dmg" ;;
            attach) set -- -nobrowse -noverify -noautoopen -mountpoint "$dir/mnt" "$dir/trial.dmg" ;;
            detach) set -- "$dir/mnt" ;;
        esac
        rc=0; "$TIME_LIMIT" "$limit" hdiutil "$step" -quiet "$@" > /dev/null 2>&1 || rc=$?
        [ "$rc" -ne 0 ] || continue
        # whatever step failed: "create" attaches the image to format it, and a failed attach may have attached it all the same
        detachImages "disk image trial: " || true
        "$TIME_LIMIT" 20 rm -rf "$dir" || true # (its mount point may be stuck)
        if [ "$rc" -eq 124 ]; then rc="no answer within $limit s"; else rc="exit code $rc"; fi
        diskImageError "\"hdiutil $step\" of a tiny test image failed ($rc)"
        return 1
    done
    "$TIME_LIMIT" 20 rm -rf "$dir" || echo "::warning::disk images: the folder of the test image could not be removed"
    echo "disk images: a test image was created, attached and detached in $((SECONDS - start)) s"
}

cmd_detach_image() # <image file>
{
    local dir
    [ $# -eq 1 ] && [ -n "$1" ] || { echo "usage: mac-runner.sh detach-image <image file>" >&2; exit 2; }
    dir="$(cd -P -- "$(dirname "$1")" && pwd -P)" || exit 1
    ROOTS="" ONLY_IMAGE="${dir%/}/$(basename "$1")" # hdiutil lists resolved paths
    detachImages "detach-image: "
}

# cleanup runs in stages, each a process of its own (mac-runner.sh __stage) with set -e in force (a stage stops at its first
# unexpected failure) and a time limit, whatever the stages before it did; GitHub gives a cancelled job 5 minutes for all of them,
# so the owner's preferences come before everything that may take long. The failed ones are listed at the end and make cleanup fail. Idempotent: a second cleanup in one job
# (after the first removed $RUNNER_TEMP's folders, TMPDIR and the state of setup among them) finds nothing to do and succeeds.
CLEANUP_FAILED=""
runStage() # <name> <time limit in seconds>
{
    local rc=0
    ROOTS="$ROOTS" CLEANUP_PID=$$ "$TIME_LIMIT" "$2" "$SELF" __stage "$1" || rc=$?
    [ "$rc" -ne 0 ] || return 0
    if [ "$rc" -eq 124 ]; then
        echo "::error::cleanup: stage \"$1\" ran out of time ($2 s) and was ended; the other stages run all the same"
    else
        echo "::error::cleanup: stage \"$1\" failed (exit code $rc); the other stages run all the same"
    fi
    CLEANUP_FAILED="$CLEANUP_FAILED $1"
}
cmd_stage() # <name>: a stage, in the process runStage starts
{
    if [ "${FFS_CI_SELF_TEST_FAIL_STAGE:-}" = "$1" ]; then echo "cleanup: $1: failure injected by the self-test"; exit 1; fi
    case "$1" in
        processes)       cleanupProcesses ;;
        preferences)     cleanupPreferences ;;
        disk-images)     cleanupImages ;;
        trash)           cleanupTrash ;;
        crash-reports)   cleanupCrashReports ;;
        launch-services) cleanupLaunchServices ;;
        build-output)    cleanupBuildOutput ;;
        cache)           cleanupCache ;;
        *) echo "mac-runner.sh: unknown cleanup stage $1" >&2; exit 2 ;;
    esac
}

# 1. processes from the checkout or $RUNNER_TEMP (apps, crashpad_handler, test binaries) that are still running
cleanupProcesses()
{
    local pid pids n=0
    pids="$(ourPids)"
    for pid in $pids; do kill -TERM "$pid" 2>/dev/null && n=$((n + 1)) || true; done
    if [ "$n" -gt 0 ]; then
        sleep 2
        pids="$(ourPids)"
        for pid in $pids; do kill -KILL "$pid" 2>/dev/null || true; done
        sleep 1
        pids="$(ourPids)"
        if [ -n "$pids" ]; then echo "::warning::cleanup: $(wc -w <<< "$pids" | tr -d ' ') process(es) still running after SIGKILL"; return 1; fi
    fi
    echo "cleanup: $n leftover process(es) ended"
}

# 2. the apps' preferences and saved window state as setup found them (see cmd_setup: only what it recorded is touched). After the
#    processes: a running app writes its preferences when it ends. Items that can't be restored stay in $OWNER_STATE, where the next
#    setup or cleanup finds them, also if this stage is ended by its time limit. Setup runs it too, for an earlier job's items
cleanupPreferences()
{
    local id item d failed=0 own=no counts="" unchanged restored newer owed
    if [ -f "$STATE_DIR/owner-state-saved" ]; then
        own=yes
        for item in savedState plist; do # all of them first: the restore of one may use up the time limit
            for id in $BUNDLE_IDS; do noteLeft "$id" "$item" 2>/dev/null || true; done # (errors would show paths)
        done
    elif ! anyOwed; then
        echo "cleanup: no saved preferences (setup did not get that far, or an earlier cleanup of this job restored them): left as they are"
        return 0
    fi
    for item in savedState plist; do
        unchanged=0 restored=0 newer=0 owed=0
        for id in $BUNDLE_IDS; do
            owed "$id" "$item" || continue
            if restoreItem "$id" "$item" "$own" 2>/dev/null; then
                case "$RESTORED" in (unchanged) unchanged=$((unchanged + 1)) ;; (restored) restored=$((restored + 1)) ;; (newer) newer=$((newer + 1)) ;; esac
            else
                owed=$((owed + 1)) failed=1
                echo "::warning::cleanup: could not restore the $item of $id; the saved copy is kept for the next job"
            fi
        done
        counts="$counts${counts:+; }$item: $unchanged unchanged, $restored restored and verified, $newer newer and left alone, $owed still owed"
    done
    echo "cleanup: $counts"
    for id in $BUNDLE_IDS; do
        for d in Caches HTTPStorages; do
            if [ -f "$STATE_DIR/$id.$d.absent" ]; then
                rm -rf "$HOME/Library/$d/$id" || { echo "::warning::cleanup: could not remove ~/Library/$d/$id"; failed=1; }
            fi
        done
    done
    if [ "$own" = no ]; then
        [ "$failed" -ne 0 ] || echo "cleanup: the preferences and saved state still kept are dealt with; setup of this job saved none"
        return "$failed"
    fi
    [ "$failed" -ne 0 ] || echo "cleanup: preferences, saved state, caches and HTTP storage of the apps as found"
    return "$failed"
}

# 3. disk images attached from the checkout or $RUNNER_TEMP (the tests' FAT/APFS images, the DMG checks). After the preferences:
#    this is the stage that hangs when macOS's disk image service does
cleanupImages()
{
    command -v hdiutil > /dev/null || { echo "cleanup: no hdiutil (not macOS): no disk images to check"; return 0; }
    detachImages "cleanup: "
}

# 4. what the tests moved to the trash and did not delete themselves (cancelled run): only listed paths that trashItemOk
#    accepts; nothing else in the trash is looked at
cleanupTrash()
{
    local item n=0 refused=0 failed=0
    if [ -f "$STATE_DIR/trash.log" ]; then
        while IFS= read -r item; do
            [ -n "$item" ] || continue
            # the tests note every place an item may end up at (e.g. also the trash of a volume that has none): only what is
            # there is checked and deleted
            [ -e "$item" ] || [ -L "$item" ] || continue
            if ! trashItemOk "$item"; then refused=$((refused + 1)); continue; fi
            rm -rf -- "$item" && n=$((n + 1)) || { echo "::warning::cleanup: could not delete a test item from the trash"; failed=1; }
        done < "$STATE_DIR/trash.log"
    fi
    echo "cleanup: $n test item(s) deleted from the trash"
    [ "$refused" -eq 0 ] || echo "::warning::cleanup: $refused existing path(s) in the trash log refused (not a test item directly in a trash folder): left alone"
    return "$failed"
}

# 5. crash reports of our binaries written during this job (not uploaded, not printed: they hold machine details)
cleanupCrashReports()
{
    local report reports n=0 r failed=0 patterns=() dir="$HOME/Library/Logs/DiagnosticReports"
    while IFS= read -r r; do # each root as given and resolved, plain and as JSON writes it ("/" as "\/" in .ips files)
        patterns+=(-e "$r/" -e "$(sed 's#/#\\/#g' <<< "$r/")")
    done <<< "$ROOTS"
    if [ -f "$STATE_DIR/job-start" ] && [ -d "$dir" ]; then
        # (find fails on a subfolder it may not read: what it listed is still checked)
        reports="$(find "$dir" -type f -newer "$STATE_DIR/job-start" 2>/dev/null)" || echo "::warning::cleanup: not all of DiagnosticReports could be searched"
        while IFS= read -r report; do
            [ -n "$report" ] || continue
            if grep -qF "${patterns[@]}" "$report" 2>/dev/null; then rm -f "$report" && n=$((n + 1)) || failed=1; fi
        done <<< "$reports"
    fi
    echo "cleanup: $n crash report(s) of test binaries deleted"
    return "$failed"
}

# 6. Launch Services: forget app bundles registered from the checkout or $RUNNER_TEMP (started apps register themselves)
cleanupLaunchServices()
{
    local lsregister="${FFS_CI_LSREGISTER:-/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister}" # (the variable: for the self-test)
    local path n=0 failed=0
    [ -x "$lsregister" ] || { echo "cleanup: no lsregister (not macOS): no app bundles to unregister"; return 0; }
    dump="$(mktemp "${RUNNER_TEMP%/}/ffs-cleanup-lsregister.XXXXXX")"
    trap 'rm -f "$dump"' EXIT
    "$lsregister" -dump > "$dump" 2>/dev/null || { echo "::warning::cleanup: lsregister -dump failed: app bundles of this job not unregistered"; return 1; }
    while IFS= read -r path; do
        if ourPath "$path"; then "$lsregister" -u "$path" > /dev/null 2>&1 && n=$((n + 1)) || failed=1; fi
    done < <(sed -nE 's/^path: +(.*\.app)( \(0x[0-9a-f]+\))?$/\1/p' "$dump" | sort -u)
    echo "cleanup: $n app bundle(s) unregistered from Launch Services"
    return "$failed"
}

# 7. build output (the next checkout would remove it too, but the disk of this Mac is the owner's); the local cache keeps the
#    libraries. Folders in $RUNNER_TEMP whose name starts with "_" belong to the runner. Write permission first: a test that
#    ended early may leave a folder it made read-only (chmod -R follows no symlinks). TMPDIR is made again, empty, for the
#    steps after a cleanup that is not the last one.
cleanupBuildOutput()
{
    local d
    for d in "$GITHUB_WORKSPACE/.build" "$GITHUB_WORKSPACE/FreeFileSync/Build"; do
        [ -e "$d" ] || continue
        chmod -R u+rwX "$d" 2>/dev/null || true
        rm -rf "$d"
    done
    find "$RUNNER_TEMP" -mindepth 1 -maxdepth 1 ! -name '_*' -exec chmod -R u+rwX {} + 2>/dev/null || true
    find "$RUNNER_TEMP" -mindepth 1 -maxdepth 1 ! -name '_*' -exec rm -rf {} +
    if [ "${TMPDIR:-}" = "${RUNNER_TEMP%/}/tmp" ]; then mkdir -p "$TMPDIR"; fi
    echo "cleanup: build output and temporary files removed"
}

# 8. cache entries unused for 14 days
cleanupCache()
{
    [ -d "$CACHE_ROOT" ] || return 0
    local e
    {
        find "$CACHE_ROOT" -mindepth 2 -maxdepth 2 -name .complete -mtime +14 | while IFS= read -r e; do rm -rf "$(dirname "$e")"; done
        rm -rf "$CACHE_ROOT"/.tmp.*
        echo "cleanup: local cache $(du -sh "$CACHE_ROOT" | cut -f1)"
    } 2>&1 | hideEntryNames
}

cmd_cleanup()
{
    [ "$selfHosted" = yes ] || return 0
    [ -n "${GITHUB_WORKSPACE:-}" ] && [ -n "${RUNNER_TEMP:-}" ] && [ -n "${RUNNER_WORKSPACE:-}" ] ||
        { echo "cleanup: GITHUB_WORKSPACE/RUNNER_TEMP/RUNNER_WORKSPACE not set" >&2; exit 2; }

    ROOTS="$(ourRoots "$GITHUB_WORKSPACE" "$RUNNER_TEMP")"
    # Together 250 s, and at most 4 s more for each stage that has to be ended: within the 5 minutes GitHub gives a cancelled job, unless
    # the steps before this one took much of them. Then the last stages don't run; the next checkout and cleanup do their work
    runStage processes       30
    runStage preferences     "${FFS_CI_SELF_TEST_PREFERENCES_LIMIT:-40}" # not enough: the next job's setup goes on, with 300 s
    runStage disk-images     45 # list 10 s, detaches 20 s each until one runs out of time: enough for one stuck image, more are cut off
    runStage trash           15
    runStage crash-reports   15
    runStage launch-services 25
    runStage build-output    65
    runStage cache           15
    echo "cleanup: $(df -h "$GITHUB_WORKSPACE" | awk 'NR == 2 { print $4 }') free"
    if [ -n "$CLEANUP_FAILED" ]; then
        echo "::error::cleanup: failed stage(s):$CLEANUP_FAILED (see the warnings above); the Mac may need a look"
        exit 1
    fi
}

# a path as a literal in a sed regular expression (with "#" as the delimiter)
sedEscape() { sed 's/[][\\.*^$#]/\\&/g' <<< "$1"; }

cmd_scrub()
{
    [ "$selfHosted" = yes ] || return 0
    local f name e sedArgs
    e="$(sedEscape "$HOME")"
    sedArgs=(-e "s#$e#~#g")
    while IFS= read -r name; do
        e="$(sedEscape "$name")"
        sedArgs+=(-e "s#$e#<private>#g")
    done < <(privateNames)
    for f in "$@"; do
        [ -f "$f" ] || continue
        LC_ALL=C sed -i '' "${sedArgs[@]}" "$f"
    done
}

# The verdict comes from grep -F alone (0: paths found, 1: none, else: an error, which fails the check too); the sed that
# shortens the found paths to ~ is for display only, and if it fails or leaves a home path, the paths are not shown at all.
cmd_check_binaries()
{
    local f r e strs matches shown rc home failed=0 patterns=() display=()
    home="$(cd -P -- "$HOME" && pwd -P)" || { echo "::error::check-binaries: the home folder can't be resolved"; return 1; }
    while IFS= read -r r; do
        patterns+=(-e "$r/")
        e="$(sedEscape "$r")" || { echo "::error::check-binaries: sed failed"; return 1; }
        display+=(-e "s#$e/#~/#g")
    done < <(printf '%s\n' "${HOME%/}" "$home" | awk '!seen[$0]++')
    for f in "$@"; do
        [ -f "$f" ] || { echo "::error::check-binaries: $f does not exist"; failed=1; continue; }
        # captured first: grep on a pipe could end strings with SIGPIPE
        strs="$(strings -a "$f")" || { echo "::error::check-binaries: strings failed on $(basename "$f")"; failed=1; continue; }
        rc=0
        matches="$(LC_ALL=C grep -F "${patterns[@]}" <<< "$strs")" || rc=$?
        case "$rc" in
            0)
                echo "::error::$(basename "$f") contains $(sort -u <<< "$matches" | wc -l | tr -d ' ') path(s) in the home folder of the build machine (shown with ~):"
                rc=0
                shown="$(LC_ALL=C sed "${display[@]}" <<< "$matches" | sort -u)" || rc=$?
                if [ "$rc" -eq 0 ] && ! LC_ALL=C grep -qF "${patterns[@]}" <<< "$shown"; then
                    sed -n 1,30p <<< "$shown" | sed 's/^/    /'
                else
                    echo "    (not shown: they could not be shortened to ~)"
                fi
                failed=1 ;;
            1)  echo "$(basename "$f"): no home folder paths" ;;
            *)  echo "::error::check-binaries: grep failed on $(basename "$f") (exit code $rc)"; failed=1 ;;
        esac
    done
    return "$failed"
}

# tests of the parts above that decide what cleanup deletes, in temporary folders only (a hosted job runs it, and any Mac can)
cmd_self_test()
{
    local fails=0 base uid
    base="$(cd -P -- "$(mktemp -d "$(t="${TMPDIR:-/tmp}"; echo "${t%/}")/mac-runner-self-test.XXXXXX")" && pwd -P)"
    SELF_TEST_DIR="$base"
    trap 'removeKept "$SELF_TEST_DIR"' EXIT
    uid="$(id -u)"
    check() # <expected 0/1> <description> <command...>
    {
        local want="$1" what="$2" got=0
        shift 2
        "$@" || got=1
        if [ "$got" = "$want" ]; then echo "ok: $what"; else echo "FAILED: $what (expected $([ "$want" = 0 ] && echo accept || echo refuse))"; fails=$((fails + 1)); fi
    }
    quiet() { "$@" > /dev/null 2>&1; }
    logTo() { local log="$1"; shift; "$@" > "$log" 2>&1; } # <log file> <command...>

    # trash validator: one accepted case, hostile ones refused
    local h="$base/home" other="$base/other"
    mkdir -p "$h/.Trash/zen_test 1 dir/sub" "$other/.Trash" "$base/linkhome" "$base/notmount/.Trashes/$uid"
    ln -s "$other/.Trash" "$base/linkhome/.Trash"
    export FFS_CI_TRASH_HOME="$h"
    check 0 "item in the home trash"               trashItemOk "$h/.Trash/zen_test 1 to recycle.txt"
    check 0 "folder item in the home trash"        trashItemOk "$h/.Trash/zen_test 1 dir"
    check 0 "sync test item in the home trash"     trashItemOk "$h/.Trash/sync_test 7 gone.txt"
    check 1 "relative path"                        trashItemOk ".Trash/zen_test 1 x"
    check 1 "other name prefix"                    trashItemOk "$h/.Trash/Important.docx"
    check 1 "bare prefix"                          trashItemOk "$h/.Trash/zen_test "
    check 1 "the trash itself"                     trashItemOk "$h/.Trash"
    check 1 "two components below the trash"       trashItemOk "$h/.Trash/zen_test 1 dir/sub"
    check 1 "dot-dot after the item"               trashItemOk "$h/.Trash/zen_test 1 dir/../../.."
    check 1 "dot-dot as the item"                  trashItemOk "$h/.Trash/.."
    check 1 "dot-dot inside the path"              trashItemOk "$h/.Trash/../.Trash/zen_test 1 x"
    check 1 "dot-dot escape with a prefix name"    trashItemOk "$h/x/../.Trash/zen_test 1 x"
    check 1 "dot component"                        trashItemOk "$h/./.Trash/zen_test 1 x"
    check 1 "trailing dot-dot"                     trashItemOk "$h/.Trash/zen_test 1/.."
    check 1 "double slash"                         trashItemOk "$h//.Trash/zen_test 1 x"
    check 1 "trailing slash"                       trashItemOk "$h/.Trash/zen_test 1 x/"
    check 1 "another folder's .Trash"              trashItemOk "$other/.Trash/zen_test 1 x"
    check 1 "symlinked .Trash"                     env FFS_CI_TRASH_HOME="$base/linkhome" "$0" __trash-ok "$base/linkhome/.Trash/zen_test 1 x"
    check 1 ".Trashes on a folder that is no mount point" trashItemOk "$base/notmount/.Trashes/$uid/zen_test 1 x"
    check 1 ".Trashes of another user"             trashItemOk "/.Trashes/$((uid + 1))/zen_test 1 x"
    check 1 "root folder"                          trashItemOk "/"
    check 1 "empty path"                           trashItemOk ""
    check 1 "newline in the path"                  trashItemOk "$h/.Trash/zen_test 1
x"
    unset FFS_CI_TRASH_HOME

    # paths of the job, as given and resolved
    mkdir -p "$base/real dir" && ln -s "$base/real dir" "$base/link dir"
    ROOTS="$(ourRoots "$base/link dir/")"
    check 0 "path below a root as given"          ourPath "$base/link dir/a/b"
    check 0 "path below a root resolved"          ourPath "$base/real dir/a"
    check 1 "the root itself"                     ourPath "$base/real dir"
    check 1 "a sibling with the root as prefix"   ourPath "$base/real dir2/a"

    # cache: a cache folder with blanks in its path, the two most recently used entries of a kind stay
    CACHE_ROOT="$base/cache with blanks"
    mkdir -p "$base/data"
    echo x > "$base/data/f"
    local k
    for k in a b c; do cacheSave kind1 "key $k" "$base/data" > /dev/null; sleep 1; done
    cacheSave kind2 "other" "$base/data" > /dev/null
    check 0 "cache: newest entries of the kind kept" test -f "$(cacheEntry "key c")/.complete" -a -f "$(cacheEntry "key b")/.complete"
    check 1 "cache: oldest entry of the kind evicted" test -e "$(cacheEntry "key a")"
    check 0 "cache: other kinds untouched"         test -f "$(cacheEntry "other")/.complete"
    check 0 "cache: restore"                       quiet cacheRestore "key b" "$base/restored"
    check 0 "cache: restored content"              test -f "$base/restored/f"
    # a restore that fails is a miss, and leaves no partial target: here the target's parent is a file, and (not as root, who
    # reads everything) an entry with an unreadable file, which cp copies around before failing
    echo x > "$base/a file"
    check 1 "cache: failed restore is a miss"      quiet cacheRestore "key b" "$base/a file/restored"
    # the commands: an entry is found from the checkout it was saved in, and only from there; their output is kept for the check that
    # no entry name is in it
    local cacheLog="$base/cache.log" ws1="$base/ws 1" ws2="$base/ws 2" wsLink="$base/ws link" entryB entryD
    mkdir -p "$ws1" "$ws2" "$base/no shasum"
    ln -s "$ws1" "$wsLink"
    printf '#!/bin/bash\nexit 1\n' > "$base/no shasum/shasum"; chmod +x "$base/no shasum/shasum"
    cacheCmd() # <checkout> <restore|save> <argument...>
    {
        local ws="$1"; shift
        : > "$base/github-output"
        env RUNNER_ENVIRONMENT=self-hosted FFS_CI_CACHE="$CACHE_ROOT" GITHUB_OUTPUT="$base/github-output" GITHUB_WORKSPACE="$ws" "$0" cache "$@" >> "$cacheLog" 2>&1
    }
    entryOf() { GITHUB_WORKSPACE="$1" cacheEntry "$2"; } # <checkout> <key>
    hit() { grep -qx "hit=$1" "$base/github-output"; }
    check 0 "cache save command"                   cacheCmd "$ws1" save kind3 "key d" "$base/data"
    check 0 "cache restore command: same checkout" cacheCmd "$ws1" restore "key d" "$base/restored d"
    check 0 "cache restore command: hit=true"      hit true
    check 0 "cache restore command: other checkout" cacheCmd "$ws2" restore "key d" "$base/restored d2"
    check 0 "cache restore command: hit=false for another checkout" hit false
    check 1 "cache: nothing restored for another checkout" test -e "$base/restored d2"
    # a symlinked checkout folder counts as its target: found while it points to the same folder, a miss when it points elsewhere
    check 0 "cache restore command: symlinked checkout" cacheCmd "$wsLink" restore "key d" "$base/restored link"
    check 0 "cache restore command: hit=true for a link to the same checkout" hit true
    rm "$wsLink"; ln -s "$ws2" "$wsLink"
    check 0 "cache restore command: link to another folder" cacheCmd "$wsLink" restore "key d" "$base/restored link 2"
    check 0 "cache restore command: hit=false when the link's target has changed" hit false
    # no hash: a miss and a failed save, never an entry name without one
    check 1 "cache: no entry name without a hash"  quiet env PATH="$base/no shasum:$PATH" FFS_CI_CACHE="$CACHE_ROOT" "$0" __cache-entry "key d"
    check 1 "cache: no entry name for a missing checkout folder" quiet entryOf "$base/no such folder" "key d"
    check 0 "cache restore command: no hash"       quiet env PATH="$base/no shasum:$PATH" RUNNER_ENVIRONMENT=self-hosted FFS_CI_CACHE="$CACHE_ROOT" GITHUB_OUTPUT="$base/github-output" GITHUB_WORKSPACE="$ws1" "$0" cache restore "key d" "$base/restored none"
    check 0 "cache restore command: hit=false without a hash" hit false
    check 1 "cache save command: fails without a hash" quiet env PATH="$base/no shasum:$PATH" RUNNER_ENVIRONMENT=self-hosted FFS_CI_CACHE="$CACHE_ROOT" GITHUB_WORKSPACE="$ws1" "$0" cache save kind4 "key e" "$base/data"
    check 1 "cache: nothing saved without a hash"  quiet ls -d "$CACHE_ROOT/key e"*
    # the salt: only for this user, kept, and what makes the name
    check 0 "cache: salt readable by this user only" test "$(ls -l "$CACHE_ROOT/.salt" | cut -c1-10)" = "-rw-------"
    entryD="$(entryOf "$ws1" "key d")"
    check 0 "cache: same salt, same name"          test "$(entryOf "$ws1" "key d")" = "$entryD"
    check 1 "cache: another salt, another name"    test "$(FFS_CI_CACHE="$base/other cache"; CACHE_ROOT="$FFS_CI_CACHE"; basename "$(entryOf "$ws1" "key d")")" = "$(basename "$entryD")"
    chmod 644 "$CACHE_ROOT/.salt"
    check 0 "cache: salt with looser permissions still used" test "$(entryOf "$ws1" "key d")" = "$entryD"
    check 0 "cache: ... and made private again"    test "$(ls -l "$CACHE_ROOT/.salt" | cut -c1-10)" = "-rw-------"
    saltCase() # <cache folder> <content of its .salt>: the entry's name is made with a new, valid and private salt that stays
    (
        CACHE_ROOT="$1"
        mkdir -p "$CACHE_ROOT"; printf '%s' "$2" > "$CACHE_ROOT/.salt"
        first="$(entryOf "$ws1" "key d")" && [ "$(entryOf "$ws1" "key d")" = "$first" ] &&
            readSalt "$CACHE_ROOT/.salt" > /dev/null && [ "$(cat "$CACHE_ROOT/.salt")" != "$2" ] &&
            [ "$(ls -l "$CACHE_ROOT/.salt" | cut -c1-10)" = "-rw-------" ] && ! ls "$CACHE_ROOT"/.tmp.* > /dev/null 2>&1
    )
    check 0 "cache: empty salt replaced"           saltCase "$base/salt empty" ""
    check 0 "cache: damaged salt replaced"         saltCase "$base/salt damaged" "0123456789abcdef"
    parallelSalt() # processes that need the salt of a new cache at the same time all get the same one
    (
        for round in 1 2 3 4 5; do
            CACHE_ROOT="$base/salt parallel $round"
            for n in 1 2 3 4 5 6 7 8; do entryOf "$ws1" "key d" > "$base/parallel.$n" & done
            wait
            [ "$(cat "$base"/parallel.* | wc -l | tr -d ' ')" = 8 ] && [ "$(sort -u "$base"/parallel.*)" = "$(entryOf "$ws1" "key d")" ] || return 1
        done
    )
    check 0 "cache: one salt for parallel first uses" parallelSalt
    if [ "$uid" -ne 0 ]; then
        entryB="$(cacheEntry "key b")"
        echo y > "$entryB/data/unreadable"; chmod 000 "$entryB/data/unreadable"
        check 1 "cache: restore of an unreadable entry is a miss" quiet cacheRestore "key b" "$base/partial"
        check 1 "cache: no partial target left"    test -e "$base/partial"
        chmod 644 "$entryB/data/unreadable"
        echo y > "$entryD/data/unreadable"; chmod 000 "$entryD/data/unreadable"
        check 0 "cache restore command: exit code 0 on a failed restore" cacheCmd "$ws1" restore "key d" "$base/partial"
        check 0 "cache restore command: hit=false on a failed restore" hit false
        chmod 644 "$entryD/data/unreadable"
    else
        echo "skipped: restore of an unreadable cache entry (root reads everything)"
    fi
    # evictions, also of an entry with a name of the first version; then: no hash and no salt in anything the commands printed
    mkdir -p "$CACHE_ROOT/old-fpm-0123abcd"; echo kind3 > "$CACHE_ROOT/old-fpm-0123abcd/.kind"
    touch -t 202001010000 "$CACHE_ROOT/old-fpm-0123abcd/.complete"; touch -t 202001020000 "$entryD/.complete"
    check 0 "cache save command: second entry"     cacheCmd "$ws1" save kind3 "key f" "$base/data"
    check 0 "cache save command: third entry"      cacheCmd "$ws1" save kind3 "key g" "$base/data"
    check 1 "cache: entry evicted by the command"  test -e "$entryD"
    check 0 "cache output: evicted keys are named" test "$(grep -cxE 'local cache: evicting (old-fpm|key d)' "$cacheLog")" = 2
    check 0 "cache output: hits, misses and saves are named" test "$(grep -cE '^local cache (hit|miss|saved): key [dfg]( |$)' "$cacheLog")" -ge 6
    check 1 "cache output: no hash of the checkout's folder" grep -qE "$(basename "$entryD" | sed 's/.*[.]//')|0123abcd|[.][0-9a-f]{16}" "$cacheLog"
    check 1 "cache output: no salt"                grep -qF "$(cat "$CACHE_ROOT/.salt")" "$cacheLog"

    # check-binaries: a home folder path with characters special to sed (".", "#", "[", "*") is still found, and shown with ~
    local weird="$base/h.o#m[e*x"
    mkdir -p "$weird"
    printf 'some text\0%s/src/build/x.o\0more\0' "$weird" > "$base/dirty.bin"
    printf 'some text\0/opt/other/x.o\0' > "$base/clean.bin"
    check 1 "check-binaries: home path with special characters found" logTo "$base/cb.log" env HOME="$weird" "$0" check-binaries "$base/dirty.bin"
    check 0 "check-binaries: found path shown with ~"   grep -qF '~/src/build/x.o' "$base/cb.log"
    check 1 "check-binaries: home path itself not shown" grep -qF "$weird" "$base/cb.log"
    check 0 "check-binaries: clean binary passes"        quiet env HOME="$weird" "$0" check-binaries "$base/clean.bin"
    check 1 "check-binaries: missing binary fails"       quiet env HOME="$weird" "$0" check-binaries "$base/missing.bin"

    # cleanup in a made-up job (its own checkout, $RUNNER_TEMP, cache and a bundle id no app has; nothing of this job was
    # started, mounted or trashed, so the stages that look at processes, disk images, the trash, crash reports and Launch
    # Services find nothing): twice in a row, as macos-runner-diagnostics.yml does, the second time without TMPDIR (the first
    # removed it before it was made again: here removed by hand); and a failing stage does not stop the ones after it
    local job="$base/job"
    mkdir -p "$job/ws/.build/x" "$job/ws/FreeFileSync/Build/y" "$job/rt/tmp/test dir/ro" "$job/rt/_runner" "$job/rt/ffs-ci-state" "$job/cache/.tmp.1"
    chmod 555 "$job/rt/tmp/test dir"
    jobCleanup() # <VAR=value>...
    {
        env RUNNER_ENVIRONMENT=self-hosted RUNNER_WORKSPACE="$job" GITHUB_WORKSPACE="$job/ws" RUNNER_TEMP="$job/rt" TMPDIR="$job/rt/tmp" \
            FFS_CI_CACHE="$job/cache" FFS_CI_BUNDLE_IDS=io.github.cuong-tran.ffs-ci-self-test "$@" "$0" cleanup > "$job/cleanup.log" 2>&1
    }
    check 0 "cleanup: first run"                      jobCleanup
    check 0 "cleanup: build output removed"           test ! -e "$job/ws/.build" -a ! -e "$job/ws/FreeFileSync/Build"
    check 0 "cleanup: temporary files removed, also a read-only folder" test ! -e "$job/rt/tmp/test dir" -a ! -e "$job/rt/ffs-ci-state"
    check 0 "cleanup: the runner's folders kept, TMPDIR made again" test -d "$job/rt/_runner" -a -d "$job/rt/tmp"
    check 0 "cleanup: partial cache entries removed"  test ! -e "$job/cache/.tmp.1"
    rm -rf "$job/rt/tmp"
    check 0 "cleanup: second run, TMPDIR missing"     jobCleanup
    grep -q '::error::' "$job/cleanup.log" && { echo "FAILED: cleanup: second run reported an error:"; sed 's/^/    /' "$job/cleanup.log"; fails=$((fails + 1)); }
    mkdir -p "$job/ws/.build/z" "$job/cache/.tmp.2"
    check 1 "cleanup: a failing stage fails cleanup"  jobCleanup FFS_CI_SELF_TEST_FAIL_STAGE=disk-images
    check 0 "cleanup: the failing stage is named"     grep -qF 'stage "disk-images" failed' "$job/cleanup.log"
    check 0 "cleanup: the stages after it ran"        test ! -e "$job/ws/.build" -a ! -e "$job/cache/.tmp.2"

    # time-limit.pl inside time-limit.pl: a command that ignores SIGTERM ends when the outer limit is reached, although the script
    # between the two ends at once
    cat > "$base/stubborn.sh" <<'EOF'
#!/bin/bash
trap '' TERM
echo $$ > "$1"
while :; do sleep 1; done
EOF
    cat > "$base/between.sh" <<'EOF'
#!/bin/bash
"$1" 60 /bin/bash "$2" "$3"
EOF
    check 1 "time limit: nested, outer one reached"   quiet "$TIME_LIMIT" 2 /bin/bash "$base/between.sh" "$TIME_LIMIT" "$base/stubborn.sh" "$base/stubborn.pid"
    check 0 "time limit: ... the command had started"  test -s "$base/stubborn.pid"
    check 1 "time limit: ... and does not run any more" quiet kill -0 "$(cat "$base/stubborn.pid")"

    # an hdiutil that hangs: every call ends, cleanup restores the preferences first and goes on after the disk image stage, setup's
    # check fails. The fakes answer "info" with an empty list or one image of this job, and note their calls
    local fake="$base/fake" info="$base/fake-info.plist"
    mkdir -p "$fake" "$job/ws" "$job/rt"
    cat > "$fake/hdiutil" <<'EOF'
#!/bin/bash
echo "$1" >> "$FAKE_LOG"
case " $FAKE_HANG " in (*" $1 "*) exec sleep 300 ;; esac
case " $FAKE_FAIL " in (*" $1 "*) exit 1 ;; esac
if [ "$1" = info ]; then cat "$FAKE_INFO"; fi
EOF
    chmod +x "$fake/hdiutil"
    fakeInfo() # [<image file>]: the image list
    {
        echo '<?xml version="1.0" encoding="UTF-8"?><plist version="1.0"><dict><key>images</key><array>'
        [ $# -eq 0 ] || echo "<dict><key>image-path</key><string>$1</string><key>system-entities</key><array><dict><key>dev-entry</key><string>/dev/disk999</string></dict></array></dict>"
        echo '</array></dict></plist>'
    } > "$info"
    trial() # <VAR=value>...
    {
        : > "$base/fake.log"
        env PATH="$fake:$PATH" FAKE_INFO="$info" FAKE_LOG="$base/fake.log" FAKE_HANG="" FAKE_FAIL="" GITHUB_WORKSPACE="$job/ws" RUNNER_TEMP="$job/rt" "$@" \
            "$0" __check-disk-images > "$base/trial.log" 2>&1
    }
    calls() { tr '\n' ' ' < "$base/fake.log"; }
    if [ -x /usr/libexec/PlistBuddy ]; then
        fakeInfo
        check 0 "disk image check: passes"             trial
        check 0 "disk image check: create, attach and detach tried" test "$(calls)" = "info create attach detach "
        check 1 "disk image check: failed attach"      trial FAKE_FAIL=attach
        check 0 "disk image check: ... looks for the image afterwards" test "$(calls)" = "info create attach info "
        check 0 "disk image check: ... names the call and the advice" grep -qE '^::error::.*"hdiutil attach".*exit code 1.*When disk images hang' "$base/trial.log"
        check 1 "disk image check: failed create"      trial FAKE_FAIL=create
        check 0 "disk image check: ... looks for the image afterwards" test "$(calls)" = "info create info "
        check 1 "disk image check: hanging list"       trial FAKE_HANG=info
        check 0 "disk image check: ... fails with the advice" grep -q '^::error::.*When disk images hang' "$base/trial.log"
        fakeInfo "$job/rt/tmp/x/volume.dmg"
        check 0 "disk image check: leftover image detached" trial
        check 0 "disk image check: ... before the trial, with a warning" test "$(calls)" = "info detach create attach detach " -a "$(grep -c '::warning::1 disk image' "$base/trial.log")" = 1
        check 1 "disk image check: leftover image that can't be detached" trial FAKE_FAIL=detach
        fakeInfo "/somewhere/else/volume.dmg"
        check 0 "disk image check: other images left alone" trial
        check 0 "disk image check: ... not detached"   test "$(calls)" = "info create attach detach "
        check 1 "disk image check: no trial folder left" quiet ls -d "$job/rt"/ffs-*

        fakeInfo "$job/rt/tmp/x/volume.dmg"
        mkdir -p "$job/ws/.build/z"
        : > "$base/fake.log"
        check 1 "cleanup: a hanging detach fails cleanup" jobCleanup PATH="$fake:$PATH" FAKE_INFO="$info" FAKE_LOG="$base/fake.log" FAKE_HANG=detach FAKE_FAIL=""
        check 0 "cleanup: ... with a message"          grep -qF 'could not detach /dev/disk999: hdiutil did not answer within 20 s' "$job/cleanup.log"
        check 0 "cleanup: ... the preferences come before it" test "$(grep -n '^cleanup: no saved preferences' "$job/cleanup.log" | cut -d: -f1)" -lt "$(grep -n 'did not answer' "$job/cleanup.log" | cut -d: -f1)"
        check 0 "cleanup: ... the stages after it ran" test ! -e "$job/ws/.build"
        check 1 "cleanup: ... no other stage failed"   grep -qE 'stage "([^d]|d[^i])' "$job/cleanup.log"
    else
        echo "skipped: hanging hdiutil (no PlistBuddy: not macOS)"
    fi

    # the owner's app preferences and window state: setup and cleanup of made-up jobs with a home folder of their own, a fake
    # "defaults" that keeps each domain in a file, and restores that are slow or fail
    local home="$base/prefs home" tools="$base/fake prefs" pjob="$base/prefs job" id=io.github.cuong-tran.ffs-ci-self-test win
    win="$home/Library/Saved Application State/$id.savedState"
    mkdir -p "$home/domains" "$home/Library/Saved Application State" "$tools"
    cat > "$tools/defaults" <<'EOF'
#!/bin/bash
f="$HOME/domains/$2"
case " $FAKE_FAIL " in (*" $1 "*) exit 1 ;; esac
case " $FAKE_SLOW " in (*" $1 "*) sleep 4 ;; esac
case " $FAKE_NOOP " in (*" $1 "*) exit 0 ;; esac
none() { echo "Error: Domain '$1' not found." >&2; exit 1; }
case "$1" in # like the real one: a deleted domain (here an empty file) reads as an empty dictionary, and a second "delete" fails
    read)   [ -f "$f" ] || none "$2"; if [ -s "$f" ]; then cat "$f"; else printf '{\n}\n'; fi ;;
    export) if [ -s "$f" ]; then cat "$f"; else printf '<plist version="1.0">\n<dict/>\n</plist>\n'; fi ;;
    import) cat "$3" >> "$f" ;; # merges, like the real one
    delete) [ -s "$f" ] || none "$2"; : > "$f" ;;
esac
EOF
    printf '#!/bin/bash\ncase " $FAKE_FAIL " in (*" ditto "*) mkdir "$2"; exit 1 ;; esac\ncase " $FAKE_NOOP " in (*" ditto "*) exit 0 ;; esac\ncase " $FAKE_SLOW " in (*" ditto "*) mkdir "$2"; sleep 4 ;; esac\n[ ! -x /usr/bin/ditto ] || exec /usr/bin/ditto "$1" "$2"\nexec /bin/cp -Rp "$1/" "$2"\n' > "$tools/ditto"
    # like macOS 15 also on later versions: a read-only folder can't be renamed. FAKE_FAIL: mv-new, chmod-new, rm-old (after deleting a part)
    printf '#!/bin/bash\ncase " $FAKE_FAIL |$1" in (*" mv-new "*"|"*.ffs-ci-new) exit 1 ;; esac\n[ ! -d "$1" ] || [ -L "$1" ] || [ -w "$1" ] || exit 1\nexec /bin/mv "$@"\n' > "$tools/mv"
    printf '#!/bin/bash\ncase " $FAKE_FAIL |$*" in (*" chmod-new "*"|u+rwx "*.ffs-ci-new) exit 1 ;; esac\nexec /bin/chmod "$@"\n' > "$tools/chmod"
    printf '#!/bin/bash\ncase " $FAKE_FAIL |$*" in (*" rm-old "*"|"*.ffs-ci-old) /bin/rm -f "$2/windows"; exit 1 ;; esac\nexec /bin/rm "$@"\n' > "$tools/rm"
    chmod +x "$tools"/*
    prefsJob() # <setup|cleanup|stage: only that stage of cleanup> <VAR=value>...: like the runner, "setup" starts with an empty $RUNNER_TEMP
    {
        local cmd="$1" run=("$1"); shift
        [ "$cmd" != stage ] || run=(__stage preferences)
        [ "$cmd" != setup ] || rm -rf "$pjob/rt"
        mkdir -p "$pjob/ws" "$pjob/rt"
        [ "$cmd" = setup ] || set -- FFS_CI_SELF_TEST_PREFERENCES_LIMIT=20 PREFERENCES_CALL_LIMIT=2 "$@"
        env PATH="$tools:$PATH" HOME="$home" RUNNER_ENVIRONMENT=self-hosted RUNNER_WORKSPACE="$pjob" GITHUB_WORKSPACE="$pjob/ws" RUNNER_TEMP="$pjob/rt" \
            TMPDIR="$base" GITHUB_ENV="" GITHUB_OUTPUT="" FFS_CI_CACHE="$pjob/cache" FFS_CI_BUNDLE_IDS="$id" FFS_CI_MIN_FREE_GB=0 FFS_CI_LSREGISTER=/none \
            FAKE_FAIL="" FAKE_SLOW="" FAKE_NOOP="" "$@" "$0" "${run[@]}" > "$pjob/$cmd.log" 2>&1
    }
    setState() { echo "$1" > "$home/domains/$id"; rm -rf "$win"; mkdir -p "$win"; echo "$1" > "$win/windows"; } # <content>
    isState() { [ "$(cat "$home/domains/$id")" = "$1" ] && [ "$(cat "$win/windows")" = "$1" ] && [ "$(ls "$home/Library/Saved Application State" | wc -l | tr -d ' ')" = 1 ]; }
    noneKept() { ! ls "$pjob/ffs-ci-owner-state"/* > /dev/null 2>&1; }
    setState owner
    check 0 "preferences: setup"                       prefsJob setup
    setState test
    check 0 "preferences: cleanup"                     prefsJob cleanup
    check 0 "preferences: ... restores them"           isState owner
    check 0 "preferences: ... and keeps no copy"       noneKept
    check 0 "preferences: ... and counts them"         grep -qx "cleanup: savedState: 0 unchanged, 1 restored and verified, 0 newer and left alone, 0 still owed; plist: 0 unchanged, 1 restored and verified, 0 newer and left alone, 0 still owed" "$pjob/cleanup.log"
    prefsJob setup; prefsJob cleanup
    check 0 "preferences: ... and counts unchanged ones" grep -q "savedState: 1 unchanged, 0 restored.*plist: 1 unchanged, 0 restored" "$pjob/cleanup.log"
    # a read-only window state folder: its copies are read-only, too
    chmod 555 "$win"
    check 0 "preferences: read-only window state: setup" prefsJob setup
    chmod 755 "$win"; setState test
    check 0 "preferences: ... cleanup"                 prefsJob cleanup
    check 0 "preferences: ... restored, with its mode" test "$(cat "$win/windows")" = owner -a "$(ls -ld "$win" | cut -c1-10)" = dr-xr-xr-x
    check 0 "preferences: ... no copy left"            noneKept
    check 0 "preferences: ... the next setup"          prefsJob setup
    chmod 555 "$pjob/ffs-ci-owner-state/$id.savedState" "$pjob/ffs-ci-owner-state/$id.plist"
    chmod 755 "$win"; setState test
    check 0 "preferences: read-only item folders: cleanup" prefsJob cleanup
    check 0 "preferences: ... no copy left"            noneKept
    chmod 755 "$win"
    # the job changed a file in the read-only folder: the folder to be replaced is read-only, too
    winIs() { [ "$(cat "$win/windows")" = "$1" ] && [ "$(folderMode "$win")" = "$2" ] && [ "$(ls "$home/Library/Saved Application State" | wc -l | tr -d ' ')" = 1 ]; } # <content> <mode>
    setState owner; chmod 555 "$win"; prefsJob setup; echo test > "$win/windows"
    check 0 "preferences: read-only window state changed in place: cleanup" prefsJob cleanup
    check 0 "preferences: ... restored, with its mode" winIs owner 555
    check 0 "preferences: ... no copy left"            noneKept
    # the job changed only the mode
    prefsJob setup; chmod 755 "$win"
    check 0 "preferences: only the mode changed: cleanup" prefsJob cleanup
    check 0 "preferences: ... restored"                winIs owner 555
    check 0 "preferences: ... and counted"             grep -q "savedState: 0 unchanged, 1 restored" "$pjob/cleanup.log"
    # the swap killed before each command that changes the folder, its siblings or the mark. Afterwards: the next setup; a cleanup without
    # a setup; or the owner uses the app first (if there is a folder), then the next setup
    local step next n kills=0 states="$home/Library/Saved Application State"
    mkdir -p "$base/kill"
    cat > "$base/kill/mv" <<'EOF'
#!/bin/bash
name="${0##*/}"
case "$*" in (*"/Saved Application State/"*|*/mode)
    n=$(($(cat "$KILL_COUNT") + 1)); echo "$n" > "$KILL_COUNT"
    if [ "$n" = "$KILL_AT" ]; then
        pid=$PPID; [ "$name" != ditto ] || pid="$(ps -o ppid= -p "$PPID" | tr -d ' ')" # (ditto runs below time-limit.pl)
        kill -KILL "$pid"; exit 1
    fi ;;
esac
PATH="${PATH#*:}"; exec "$name" "$@"
EOF
    chmod +x "$base/kill/mv"
    for n in rm chmod touch ditto; do cp "$base/kill/mv" "$base/kill/$n"; done
    resetStates() { removeKept "$pjob/ffs-ci-owner-state" "$states"; mkdir "$states"; setState owner; chmod 555 "$win"; }
    for step in {1..20}; do
        for next in setup stage newer; do
            resetStates; prefsJob setup; echo test > "$win/windows"; echo 0 > "$base/kill.count"
            # (2>: bash reports the kill)
            if { prefsJob stage PATH="$base/kill:$tools:$PATH" KILL_AT="$step" KILL_COUNT="$base/kill.count"; } 2>/dev/null; then break 2; fi # all steps done
            n="preferences: swap killed at step $step, then $next"
            case "$next" in
                newer)
                    [ -d "$win" ] || continue
                    echo "newer owner" > "$win/windows"
                    check 0 "$n"                       prefsJob setup
                    check 0 "$n: it stays, with its mode" winIs "newer owner" 555 ;;
                *)
                    [ "$next" = setup ] || rm -rf "$pjob/rt"
                    check 0 "$n"                       prefsJob "$next"
                    check 0 "$n: restored, with its mode" winIs owner 555 ;;
            esac
        done
        kills=$step
    done
    check 0 "preferences: swap killed at every step"   test "$kills" -ge 8 -a "$kills" -lt 20
    # a rename that fails in the middle of the swap (no kill): the owner's copy is still the one that is restored
    neverAside() { ! ls -d "$pjob/ffs-ci-owner-state"/aside.*.saved > /dev/null 2>&1; }
    local mode
    for how in mv-new:555 mv-new:700 chmod-new:555; do
        mode="${how#*:}"
        resetStates; chmod "$mode" "$win"; prefsJob setup; chmod 755 "$win"; setState test
        n="preferences: swap fails (${how%:*}, mode $mode)"
        check 1 "$n"                                   prefsJob cleanup FAKE_FAIL="${how%:*}"
        check 1 "$n: copy kept"                        noneKept
        check 0 "$n: healthy setup"                    prefsJob setup
        check 0 "$n: ... the owner's is in use, with its mode" winIs owner "$mode"
        chmod 755 "$win"; setState test
        check 0 "$n: ... and its cleanup"              prefsJob cleanup
        check 0 "$n: ... the owner's is in use again"  winIs owner "$mode"
        check 0 "$n: ... never put aside"              neverAside
        check 0 "$n: ... no copy left"                 noneKept
    done
    # no window state before the job, and its state can't be deleted completely
    resetStates; chmod 755 "$win"; rm -rf "$win"; prefsJob setup; setState test; echo test > "$win/data"
    check 1 "preferences: none before, not deletable"  prefsJob cleanup FAKE_FAIL=rm-old
    check 0 "preferences: ... healthy setup"           prefsJob setup
    check 0 "preferences: ... none in use"             test "$(ls "$states" | wc -l | tr -d ' ')" = 0
    setState test
    check 0 "preferences: ... and its cleanup"         prefsJob cleanup
    check 0 "preferences: ... none in use again"       test "$(ls "$states" | wc -l | tr -d ' ')" = 0
    check 0 "preferences: ... never put aside"         neverAside
    # the swap killed before the restored folder gets its mode back (the commands before it: see above); then the owner changes the folder
    local last
    for how in recreated mode; do
        for step in {1..20}; do # the last step at which the owner's content is in place with the wrong mode
            resetStates; prefsJob setup; echo test > "$win/windows"; echo 0 > "$base/kill.count"
            { prefsJob stage PATH="$base/kill:$tools:$PATH" KILL_AT="$step" KILL_COUNT="$base/kill.count"; } 2>/dev/null || true
            if [ "$(cat "$win/windows" 2>/dev/null)" = owner ] && [ "$(folderMode "$win")" = 755 ]; then break; fi
        done
        check 0 "preferences: killed with the mark set ($how)" test -e "$pjob/ffs-ci-owner-state/$id.savedState/mode" -a "$step" -lt 20
        if [ "$how" = recreated ]; then rm -rf "$win"; mkdir "$win"; echo "newer owner" > "$win/windows"; last="newer owner"; else last=owner; fi
        chmod 700 "$win"
        check 0 "preferences: ... next setup"          prefsJob setup
        check 0 "preferences: ... the folder keeps the newer mode" winIs "$last" 700
        prefsJob cleanup || true
        check 0 "preferences: ... also after its cleanup" winIs "$last" 700
    done
    # special mode bits
    for mode in 1755 4755 1555; do
        resetStates; chmod "$mode" "$win"
        check 0 "preferences: mode $mode: setup"       prefsJob setup
        chmod 755 "$win"; setState test
        check 0 "preferences: mode $mode: cleanup"     prefsJob cleanup
        check 0 "preferences: mode $mode: restored"    winIs owner "$mode"
    done
    # two states put aside in the same second (a clock that stands still)
    printf '#!/bin/bash\necho 20260101-000000\n' > "$tools/date"; chmod +x "$tools/date"
    resetStates
    for n in 1 2; do
        prefsJob setup; chmod 755 "$win"; setState "test $n" # (no cleanup)
        check 0 "preferences: put aside in the same second, $n" prefsJob setup
        check 0 "preferences: ... restored"            winIs owner 555
    done
    check 0 "preferences: ... all are there"           test "$(cat "$pjob/ffs-ci-owner-state"/aside.*.savedState.found/data/windows | sort | tr '\n' ' ')" = "test 1 test 2 "
    rm "$tools/date"
    # ACLs that deny what the script needs
    if [ "$(uname -s)" = Darwin ]; then
        resetStates; chmod +a "everyone deny delete" "$win"
        for n in 1 2; do
            check 0 "preferences: ACL against deleting: setup $n" prefsJob setup
            check 0 "preferences: ... cleanup"         prefsJob cleanup
            check 0 "preferences: ... no copy left"    noneKept
            check 0 "preferences: ... the ACL stays"   grep -q "everyone deny delete" <(ls -lde "$win")
        done
        chmod -N "$win"; resetStates; chmod 755 "$win"; chmod +a "everyone deny add_file,add_subdirectory" "$win"
        prefsJob setup; chmod -N "$win"; setState test
        prefsJob cleanup || true # may fail: then the restore stays owed, and ends once the copy has no ACL (CONTRIBUTING.md)
        echo "(ACL against adding: after the cleanup $(noneKept && echo restored || echo owed))"
        noneKept || { prefsJob setup || true; chmod -N "$pjob/ffs-ci-owner-state/$id.savedState/data" 2>/dev/null || true; }
        check 0 "preferences: ACL against adding: setup" prefsJob setup
        check 0 "preferences: ... the owner's is in use" winIs owner 755
        check 0 "preferences: ... never put aside"     neverAside
        prefsJob cleanup || true
    fi
    # read-only siblings, as a kill in the swap of an earlier version of this script leaves them
    for next in "$win" "$win.ffs-ci-new"; do # the folder is there, with both siblings; it is still under its other name
        resetStates; prefsJob setup; echo test > "$win/windows"; prefsJob stage FAKE_FAIL="ditto import" || true
        rm -rf "$win.ffs-ci-new"; cp -Rp "$win" "$win.ffs-ci-new"; cp -Rp "$win" "$win.ffs-ci-old"
        if [ "$next" != "$win" ]; then chmod 755 "$win"; rm -rf "$win"; fi
        check 0 "preferences: read-only siblings: setup" prefsJob setup
        check 0 "preferences: ... restored, with its mode" winIs owner 555
        prefsJob cleanup || true
        check 0 "preferences: ... no copy left"        noneKept
    done
    removeKept "$pjob/ffs-ci-owner-state" "$states"; mkdir "$states"; setState owner
    # files an earlier version kept
    mkdir -p "$pjob/ffs-ci-owner-state"; echo absent > "$pjob/ffs-ci-owner-state/$id.plist.print"
    check 1 "preferences: files of an earlier version: setup stops the job" prefsJob setup
    check 0 "preferences: ... and says so"             grep -q '^::error::.*earlier version' "$pjob/setup.log"
    check 0 "preferences: ... they stay"               test -f "$pjob/ffs-ci-owner-state/$id.plist.print"
    rm "$pjob/ffs-ci-owner-state/$id.plist.print"
    asideIs() { [ "$(cat "$pjob/ffs-ci-owner-state"/aside.*."$1"/data "$pjob/ffs-ci-owner-state"/aside.*."$1"/data/windows 2>/dev/null)" = "$2
$2" ]; } # <saved|found> <content>: both items are there
    local how limit
    for how in FAKE_SLOW={read,export,delete,import,ditto} FAKE_FAIL={read,export,delete,import,ditto} \
               "FAKE_SLOW=read export delete import" "FAKE_FAIL=read export delete import" "FAKE_FAIL=read export import" \
               FAKE_NOOP={delete,import,ditto} "FAKE_NOOP=delete import"; do
        prefsJob setup; setState test
        prefsJob cleanup "$how" || true # it may succeed: e.g. a slow or failing "read" is no obstacle
        check 1 "preferences ($how): no path in the messages" grep -qF -e "$base" -e "$HOME" "$pjob/cleanup.log"
        if ! isState owner; then
            check 1 "preferences ($how): copy kept"    noneKept
            check 0 "preferences ($how): ... and the job says so" grep -q 'the saved copy is kept' "$pjob/cleanup.log"
        fi
        case "$how" in ("FAKE_FAIL=import"|"FAKE_FAIL=ditto"|"FAKE_NOOP=import"|"FAKE_NOOP=ditto"|"FAKE_NOOP=delete import"|"FAKE_FAIL=read export import") # fails again: that job stops before it saves or changes anything
            check 1 "preferences ($how): next setup fails too" prefsJob setup "$how"
            check 0 "preferences ($how): ... and says so" grep -q "^::error::the owner's app preferences" "$pjob/setup.log"
            prefsJob cleanup "$how" || true ;;
        esac
        check 0 "preferences ($how): a healthy setup"  prefsJob setup
        check 0 "preferences ($how): ... the owner's are in use" isState owner
        setState "test of the later job"
        check 0 "preferences ($how): ... and its cleanup" prefsJob cleanup
        check 0 "preferences ($how): ... the owner's are in use again" isState owner
        check 1 "preferences ($how): ... the owner's were never put aside" quiet ls -d "$pjob/ffs-ci-owner-state"/aside.*.saved
        rm -rf "$pjob/ffs-ci-owner-state"/aside.*.found
        check 0 "preferences ($how): ... no copy left" noneKept
    done
    # setup can't read or copy the state: the job stops, and nothing is taken for the owner's later
    for how in FAKE_FAIL={read,export,ditto} FAKE_NOOP=ditto FAKE_SLOW=read; do
        limit=(); case "$how" in (FAKE_SLOW=*) limit=(SETUP_CALL_LIMIT=2) ;; esac
        check 1 "preferences: setup with $how stops the job" prefsJob setup "$how" ${limit[@]+"${limit[@]}"}
        check 0 "preferences: ... with an error"       grep -qE '^::error::the (plist|savedState) of .* could not be read and saved' "$pjob/setup.log"
        prefsJob cleanup || true
        check 1 "preferences: ... its cleanup does not say \"as found\"" grep -q 'as found' "$pjob/cleanup.log"
        check 0 "preferences: ... they are unchanged"  isState owner
        check 0 "preferences: ... and nothing is owed" noneKept
    done
    if [ "$uid" -ne 0 ]; then
        chmod 000 "$win/windows"
        check 1 "preferences: setup with unreadable window state stops the job" prefsJob setup
        chmod 644 "$win/windows"
        prefsJob cleanup || true
    fi
    # none before the job, and a "delete" without effect
    rm -rf "$win" "$home/domains/$id"; prefsJob setup; setState test
    check 1 "preferences: none before, delete without effect" prefsJob cleanup FAKE_NOOP=delete
    check 0 "preferences: ... healthy setup"           prefsJob setup
    check 0 "preferences: ... removes the job's"       test ! -e "$win" -a ! -s "$home/domains/$id"
    prefsJob cleanup; setState owner
    # a damaged copy is never used
    prefsJob setup; setState test; prefsJob cleanup FAKE_FAIL="import delete ditto" || true
    echo damaged > "$pjob/ffs-ci-owner-state/$id.plist/data"
    check 1 "preferences: damaged copy: setup stops the job" prefsJob setup
    check 0 "preferences: ... it is not used"          test "$(cat "$home/domains/$id")" = test
    rm -rf "$pjob/ffs-ci-owner-state"; setState owner
    # ended between "delete" and "import", and nothing noted because the folder could not be written
    prefsJob setup; setState test; prefsJob cleanup FAKE_FAIL="import ditto" || true
    check 0 "preferences: domain deleted, not imported" test ! -s "$home/domains/$id"
    check 0 "preferences: ... restored by a cleanup without a setup" prefsJob cleanup
    check 0 "preferences: ... the owner's state"       isState owner
    if [ "$uid" -ne 0 ]; then
        prefsJob setup; setState test; chmod 500 "$pjob/ffs-ci-owner-state"
        prefsJob cleanup || true
        chmod 700 "$pjob/ffs-ci-owner-state"
        check 0 "preferences: kept folder not writable: restored all the same" isState owner
        check 1 "preferences: ... no path in the messages" grep -qF -e "$base" -e "$HOME" "$pjob/cleanup.log"
        setState "newer owner"
        check 0 "preferences: ... the next setup"      prefsJob setup
        check 0 "preferences: ... does not restore them again" isState "newer owner"
        prefsJob cleanup
        check 0 "preferences: ... nothing left of it"  noneKept
        setState owner
    fi
    # the owner has used the app after a failed restore (the state differs from the noted one): the newer state is never overwritten
    prefsJob setup; setState test; prefsJob cleanup FAKE_FAIL="import ditto" || true
    setState "newer owner"
    check 0 "preferences changed since: next setup"    prefsJob setup
    check 0 "preferences changed since: ... leaves them alone" isState "newer owner"
    check 0 "preferences changed since: ... with warnings" test "$(grep -c '^::warning::.*has changed since' "$pjob/setup.log")" = 2
    check 0 "preferences changed since: ... the old copies are put aside" asideIs saved owner
    setState test
    check 0 "preferences changed since: ... its cleanup" prefsJob cleanup
    check 0 "preferences changed since: ... restores the newer state" isState "newer owner"
    rm -rf "$pjob/ffs-ci-owner-state"
    # a job that ended without any cleanup: nothing was noted, so the owner's copy is restored and what is found is put aside
    setState owner; prefsJob setup; setState test
    check 0 "preferences after a job without cleanup: next setup" prefsJob setup
    check 0 "preferences after a job without cleanup: ... restores them" isState owner
    check 0 "preferences after a job without cleanup: ... with warnings" test "$(grep -c '^::warning::.*is restored now' "$pjob/setup.log")" = 2
    check 0 "preferences after a job without cleanup: ... the state found is put aside" asideIs found test
    rm -rf "$pjob/ffs-ci-owner-state" "$win" "$home/domains/$id"
    # there were none
    check 0 "preferences: setup without any"           prefsJob setup
    setState test
    check 0 "preferences: cleanup without any"         prefsJob cleanup
    check 0 "preferences: ... removes the job's"       test ! -e "$win" -a ! -s "$home/domains/$id"

    # disk image list (macOS: PlistBuddy)
    if [ -x /usr/libexec/PlistBuddy ]; then
        ROOTS="$(ourRoots "$base/ws")"
        cat > "$base/info.plist" <<EOF
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0"><dict><key>images</key><array>
<dict><key>image-path</key><string>/Users/someone/Downloads/Other.dmg</string><key>system-entities</key><array>
  <dict><key>dev-entry</key><string>/dev/disk4s1</string></dict><dict><key>dev-entry</key><string>/dev/disk4</string></dict></array></dict>
<dict><key>image-path</key><string>$base/ws/tmp/tmp.x/test image.dmg</string><key>system-entities</key><array>
  <dict><key>dev-entry</key><string>/dev/disk7s1</string></dict><dict><key>dev-entry</key><string>/dev/disk7</string></dict></array></dict>
</array></dict></plist>
EOF
        check 0 "image list: only this job's image, whole disk" test "$(attachedImages "$base/info.plist")" = /dev/disk7
        echo "not a plist" > "$base/bad.plist"
        check 1 "image list: unreadable list is an error" attachedImages "$base/bad.plist"
    else
        echo "skipped: disk image list (no PlistBuddy: not macOS)"
    fi

    [ "$fails" -eq 0 ] || { echo "== mac-runner.sh self-test: $fails failed"; return 1; }
    echo "== mac-runner.sh self-test: all passed"
}

case "${1:-}" in
    setup)          shift; cmd_setup "$@" ;;
    require-gui)    cmd_require_gui ;;
    cache)          shift; cmd_cache "$@" ;;
    detach-image)   shift; cmd_detach_image "$@" ;;
    cleanup)        cmd_cleanup ;;
    scrub)          shift; cmd_scrub "$@" ;;
    check-binaries) shift; cmd_check_binaries "$@" ;;
    self-test)      cmd_self_test ;;
    __stage)        cmd_stage "$2" ;; # for cleanup
    __check-disk-images) checkDiskImages ;; # for the self-test
    __cache-entry)  cacheEntry "$2" > /dev/null ;; # for the self-test
    __trash-ok)     trashItemOk "$2" ;; # for the self-test (a fresh process for another FFS_CI_TRASH_HOME)
    *) echo "usage: mac-runner.sh setup <need>... | require-gui | cache restore <key> <path> | cache save <kind> <key> <path> | detach-image <image file> | cleanup | scrub <file>... | check-binaries <file>... | self-test" >&2; exit 2 ;;
esac
