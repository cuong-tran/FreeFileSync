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
#                                      TMPDIR into $RUNNER_TEMP; sets the trash log the tests write (FFS_TEST_TRASH_LOG); saves
#                                      what "cleanup" restores.
#                                      Needs: bash (bash 4.4+), build (coreutils, flock, pkg-config, GNU make, cmake), timeout
#                                      (gtimeout), python3, ccache (optional), create-dmg (optional).
#   mac-runner.sh require-gui          fails on the self-hosted runner if its jobs have no window server session (apps cannot start)
#   mac-runner.sh cache restore <key> <path>       self-hosted: a persistent cache folder next to the checkout
#   mac-runner.sh cache save <kind> <key> <path>   ($RUNNER_WORKSPACE/ffs-ci-cache); "restore" copies an entry to <path> (APFS
#                                      clones: instant, no extra space) and outputs hit=true/false (a copy that fails is a miss,
#                                      with a warning, and leaves nothing at <path>); "save" stores <path> under <key>
#                                      and keeps only the two most recently used entries of <kind> (entries unused for 14 days go
#                                      as well). Entries belong to the checkout's folder: a runner moved elsewhere, cache included,
#                                      misses. The output names keys only, never the entries' folders (see cacheEntry)
#   mac-runner.sh cleanup              last step of every macOS job (if: always(), so also after a failure or a cancellation).
#                                      Self-hosted: ends processes whose executable is in the checkout or $RUNNER_TEMP (resolved
#                                      paths, from lsof), detaches disk images that live there, deletes what the tests moved to the
#                                      trash (from the trash log, each path checked by trashItemOk), deletes
#                                      crash reports of binaries from the checkout or $RUNNER_TEMP, unregisters test app bundles
#                                      from Launch Services, restores the apps' preferences and saved window state as found
#                                      (and removes their ~/Library/Caches and HTTPStorages folders if setup found none),
#                                      removes the build output, evicts old cache entries. Each of these stages runs even if one
#                                      before it failed; failed stages are named at the end and fail the step. Idempotent: a second
#                                      cleanup in the same job (TMPDIR and setup's state already gone) succeeds and changes nothing
#   mac-runner.sh scrub <file>...      self-hosted: replaces the home folder, user, host and computer names in files about to be
#                                      uploaded as artifacts (build logs); a no-op on GitHub's runners
#   mac-runner.sh check-binaries <file>...   fails if a built binary contains a path in the home folder (any runner: on GitHub's
#                                      it is /Users/runner, on the self-hosted Mac the owner's), listing them with ~
#   mac-runner.sh self-test            tests the path checks, the trash validator (hostile inputs), the cache trimming (a path
#                                      with blanks) and failed restores, check-binaries with a home path full of sed's special
#                                      characters, cleanup run twice and with a failing stage in a made-up job, and the disk image
#                                      list parsing, in temporary folders; touches nothing else
#
# Runs with macOS's bash 3.2: it has to work before Homebrew's bash is known to exist.
set -euo pipefail

selfHosted=no
[ "${RUNNER_ENVIRONMENT:-}" = self-hosted ] && selfHosted=yes
BUNDLE_IDS="${FFS_CI_BUNDLE_IDS:-io.github.cuong-tran.freefilesync io.github.cuong-tran.realtimesync}" # FreeFileSync/Source/mac_bundle.sh (FFS_CI_BUNDLE_IDS: for the self-test)
STATE_DIR="${RUNNER_TEMP:-/tmp}/ffs-ci-state" # what setup saved for cleanup (inside $RUNNER_TEMP, removed by cleanup)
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

    # tools: checked, never installed (this is the owner's Homebrew)
    local need missing="" optional="" prefix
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

    # the apps' preferences and saved window state, as found: cleanup puts them back (the start checks give the apps a fresh
    # HOME, but macOS keeps both per bundle id in the real home folder). What cleanup may do is recorded explicitly: a saved
    # copy (restore it), "<id>.absent" (there was none: delete what the job made), or nothing (couldn't be read: leave alone).
    # Never "absent" because a read failed: cleanup would delete the owner's preferences.
    local id saved d
    for id in $BUNDLE_IDS; do
        if defaults read "$id" > /dev/null 2> "$STATE_DIR/defaults.err"; then
            defaults export "$id" "$STATE_DIR/$id.plist.part" && mv "$STATE_DIR/$id.plist.part" "$STATE_DIR/$id.plist" ||
                { echo "::error::could not save the preferences of $id for cleanup"; exit 1; }
        elif grep -q 'does not exist' "$STATE_DIR/defaults.err"; then
            touch "$STATE_DIR/$id.absent"
        else
            echo "::warning::the preferences of $id could not be read: cleanup leaves them alone"
        fi
        saved="$HOME/Library/Saved Application State/$id.savedState"
        if [ -e "$saved" ] || [ -L "$saved" ]; then
            ditto "$saved" "$STATE_DIR/$id.savedState" && touch "$STATE_DIR/$id.savedState.saved" ||
                { echo "::error::could not save the saved application state of $id for cleanup"; exit 1; }
        else
            touch "$STATE_DIR/$id.savedState.absent"
        fi
        # what macOS keeps per bundle id beside them (seen on the owner's Mac): removed by cleanup only if setup found none
        for d in Caches HTTPStorages; do
            [ -e "$HOME/Library/$d/$id" ] || [ -L "$HOME/Library/$d/$id" ] || touch "$STATE_DIR/$id.$d.absent"
        done
    done
    rm -f "$STATE_DIR/defaults.err"
    echo "self-hosted runner prepared: names masked, TMPDIR in \$RUNNER_TEMP, app preferences saved for cleanup"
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
ROOTS=""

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
# path as started: absolute, as the workflows start the apps). Never this script or its parent.
ourPids()
{
    {
        local line pid="" first=no p exe
        { lsof -a -u "$(id -u)" -d txt -Fpn 2>/dev/null || true; } | while IFS= read -r line; do
            case "$line" in
                (p*) pid="${line#p}" first=yes ;;
                (n*) if [ "$first" = yes ] && ourPath "${line#n}"; then echo "$pid"; fi; first=no ;;
            esac
        done
        ps -x -o pid=,comm= | while read -r p exe; do if ourPath "$exe"; then echo "$p"; fi; done
    } | awk -v self=$$ -v parent=$PPID 'NF && $1 != self && $1 != parent && !seen[$1]++'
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
# inside $ROOTS; fails if the file can't be read as a property list (read with PlistBuddy: always there, unlike python3)
attachedImages()
{
    local f="$1" buddy=/usr/libexec/PlistBuddy i=0 j path dev best
    "$buddy" -c 'Print :' "$f" >/dev/null 2>&1 || return 1
    while "$buddy" -c "Print :images:$i" "$f" >/dev/null 2>&1; do
        path="$("$buddy" -c "Print :images:$i:image-path" "$f" 2>/dev/null || true)"
        if [ -n "$path" ] && ourPath "$path"; then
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

# cleanup runs in stages, each a subshell with set -e in force (a stage stops at its first unexpected failure) whatever the
# stages before it did; the failed ones are listed at the end and make cleanup fail. Idempotent: a second cleanup in one job
# (after the first removed $RUNNER_TEMP's folders, TMPDIR and the state of setup among them) finds nothing to do and succeeds.
CLEANUP_FAILED=""
runStage() # <name> <function>; not inside "if", "&&" or "||" (bash would ignore set -e in the stage)
{
    local rc
    set +e
    (
        set -e
        if [ "${FFS_CI_SELF_TEST_FAIL_STAGE:-}" = "$1" ]; then echo "cleanup: $1: failure injected by the self-test"; exit 1; fi
        "$2"
    )
    rc=$?
    set -e
    if [ "$rc" -ne 0 ]; then
        echo "::error::cleanup: stage \"$1\" failed (exit code $rc); the other stages ran"
        CLEANUP_FAILED="$CLEANUP_FAILED $1"
    fi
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

# 2. disk images attached from the checkout or $RUNNER_TEMP (the tests' FAT/APFS images, the DMG checks); a list that can't be
#    read is an error, not "0 detached". The list goes to a file of its own in $RUNNER_TEMP, not under TMPDIR, which an earlier
#    cleanup may have removed
cleanupImages()
{
    command -v hdiutil > /dev/null || { echo "cleanup: no hdiutil (not macOS): no disk images to check"; return 0; }
    local dev devs n=0 failed=0
    info="$(mktemp "${RUNNER_TEMP%/}/ffs-cleanup-hdiutil.XXXXXX")"
    trap 'rm -f "$info"' EXIT # (this stage's subshell; info is not local, so that the trap still sees it)
    hdiutil info -plist > "$info" || { echo "::warning::cleanup: hdiutil info failed: disk images of this job not checked"; return 1; }
    devs="$(attachedImages "$info")" || { echo "::warning::cleanup: hdiutil's image list could not be read: disk images of this job not checked"; return 1; }
    while IFS= read -r dev; do
        [ -n "$dev" ] || continue
        hdiutil detach -force "$dev" > /dev/null 2>&1 && n=$((n + 1)) || { echo "::warning::cleanup: could not detach $dev"; failed=1; }
    done <<< "$devs"
    echo "cleanup: $n disk image(s) detached"
    return "$failed"
}

# 3. what the tests moved to the trash and did not delete themselves (cancelled run): only listed paths that trashItemOk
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

# 4. crash reports of our binaries written during this job (not uploaded, not printed: they hold machine details)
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

# 5. Launch Services: forget app bundles registered from the checkout or $RUNNER_TEMP (started apps register themselves)
cleanupLaunchServices()
{
    local lsregister=/System/Library/Frameworks/CoreServices.framework/Frameworks/LaunchServices.framework/Support/lsregister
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

# 6. the apps' preferences and saved window state as setup found them (see cmd_setup: only what it recorded is touched)
cleanupPreferences()
{
    [ -d "$STATE_DIR" ] || { echo "cleanup: no state of setup (an earlier cleanup of this job used it): preferences left as they are"; return 0; }
    local id saved d failed=0
    for id in $BUNDLE_IDS; do
        if [ -f "$STATE_DIR/$id.plist" ]; then
            defaults import "$id" "$STATE_DIR/$id.plist" 2>/dev/null || { echo "::warning::cleanup: could not restore the preferences of $id"; failed=1; }
        elif [ -f "$STATE_DIR/$id.absent" ]; then
            defaults delete "$id" > /dev/null 2>&1 || true # (fails when the job made none: nothing to delete)
        fi
        saved="$HOME/Library/Saved Application State/$id.savedState"
        if [ -f "$STATE_DIR/$id.savedState.saved" ]; then
            { rm -rf "$saved" && ditto "$STATE_DIR/$id.savedState" "$saved"; } || { echo "::warning::cleanup: could not restore the saved state of $id"; failed=1; }
        elif [ -f "$STATE_DIR/$id.savedState.absent" ]; then
            rm -rf "$saved" || { echo "::warning::cleanup: could not remove the saved state of $id"; failed=1; }
        fi
        for d in Caches HTTPStorages; do
            if [ -f "$STATE_DIR/$id.$d.absent" ]; then
                rm -rf "$HOME/Library/$d/$id" || { echo "::warning::cleanup: could not remove ~/Library/$d/$id"; failed=1; }
            fi
        done
    done
    echo "cleanup: preferences, saved state, caches and HTTP storage of the apps as found"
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
    [ -n "${GITHUB_WORKSPACE:-}" ] && [ -n "${RUNNER_TEMP:-}" ] || { echo "cleanup: GITHUB_WORKSPACE/RUNNER_TEMP not set" >&2; exit 2; }

    ROOTS="$(ourRoots "$GITHUB_WORKSPACE" "$RUNNER_TEMP")"
    runStage processes      cleanupProcesses
    runStage disk-images    cleanupImages
    runStage trash          cleanupTrash
    runStage crash-reports  cleanupCrashReports
    runStage launch-services cleanupLaunchServices
    runStage preferences    cleanupPreferences
    runStage build-output   cleanupBuildOutput
    runStage cache          cleanupCache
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
    trap 'rm -rf "$SELF_TEST_DIR"' EXIT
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
        env RUNNER_ENVIRONMENT=self-hosted GITHUB_WORKSPACE="$job/ws" RUNNER_TEMP="$job/rt" TMPDIR="$job/rt/tmp" \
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
    cleanup)        cmd_cleanup ;;
    scrub)          shift; cmd_scrub "$@" ;;
    check-binaries) shift; cmd_check_binaries "$@" ;;
    self-test)      cmd_self_test ;;
    __cache-entry)  cacheEntry "$2" > /dev/null ;; # for the self-test
    __trash-ok)     trashItemOk "$2" ;; # for the self-test (a fresh process for another FFS_CI_TRASH_HOME)
    *) echo "usage: mac-runner.sh setup <need>... | require-gui | cache restore <key> <path> | cache save <kind> <key> <path> | cleanup | scrub <file>... | check-binaries <file>... | self-test" >&2; exit 2 ;;
esac
