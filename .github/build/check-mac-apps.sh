#!/usr/bin/env bash
# The checks of the built Mac apps (FreeFileSync/Build/Bin/macos-<arch>/{FreeFileSync,RealTimeSync}.app), shared by macos-build.yml and
# mac-runner.yml:
#   check-mac-apps.sh bundles <arch>             signatures, Info.plist, architecture, deployment target, no library outside the system:
#                                                the bundles run on any Mac of the architecture
#   check-mac-apps.sh no-crash-reporting <arch>  a default build has no Sentry code, no DSN and no crashpad_handler
#   check-mac-apps.sh starts <arch>              each app starts with a fresh HOME, shows its window (checked by title), ends on SIGTERM
#                                                without crashing (x86_64 under Rosetta 2). FreeFileSync twice: first start (About dialog,
#                                                the main window as a second screenshot), then with a configuration of two existing folders
#                                                and global settings that skip the first-start dialogs, so the main window shows a
#                                                comparison result (buttons refreshed). SENTRY_BUILD=1: a third time, for the notice about
#                                                crash reports. Screenshots go to screenshots/ (on GitHub's runners only, see
#                                                check-mac-app-starts.sh)
#   check-mac-apps.sh batch <arch>               FreeFileSync in batch mode: a mirror job must end with exit code 0 and leave the right
#                                                folder equal to the left one
# starts and batch need $RUNNER_TEMP/sync-bin/sync_test (Tests/sync/run.sh with SYNC_TEST_BIN), which writes their configurations with the
# engine's own config writer, and a window server session (mac-runner.sh require-gui). They are skipped with a warning where the
# architecture doesn't run.
set -euo pipefail
usage() { echo "usage: $0 bundles|no-crash-reporting|starts|batch arm64|x86_64" >&2; exit 2; }
[ $# -eq 2 ] || usage
case "$2" in arm64|x86_64) arch="$2" ;; *) usage ;; esac
cd "$(dirname "$0")/../.."
bin="FreeFileSync/Build/Bin/macos-$arch"

skipIfNotRunnable() # <what is skipped>
{
    if ! arch "-$arch" /usr/bin/true 2>/dev/null; then
        echo "::warning::$arch binaries do not run on this Mac ($(uname -m)$([ "$arch" != x86_64 ] || echo ', no Rosetta 2')): $arch $1"
        exit 0
    fi
}

checkBundles()
{
    local target app bundle exe minos libraries nonSystem
    target="$(sed -nE 's/^FFS_MACOS_DEPLOYMENT_TARGET=([0-9.]+).*/\1/p' .github/build/common.sh)"
    for app in FreeFileSync RealTimeSync; do
        bundle="$bin/$app.app"
        exe="$bundle/Contents/MacOS/$app"
        codesign --verify --strict --verbose=2 "$bundle"
        plutil -lint "$bundle/Contents/Info.plist"
        lipo -info "$exe"
        [ "$(lipo -archs "$exe")" = "$arch" ] || { echo "::error::$exe is not $arch only"; exit 1; }
        minos="$(otool -l "$exe" | awk '/LC_BUILD_VERSION/ { found = 1 } found && $1 == "minos" && !done { print $2; done = 1 }')"
        [ "$minos" = "$target" ] || { echo "::error::$exe is built for macOS $minos, not $target"; exit 1; }
        libraries="$(otool -L "$exe")"
        echo "$libraries"
        if nonSystem="$(tail -n +2 <<< "$libraries" | grep -vE '^\s+(/usr/lib/|/System/Library/)')"; then
            echo "::error::$app links libraries outside the system:"; echo "$nonSystem"; exit 1
        fi
    done
}

checkNoCrashReporting()
{
    local app
    Tests/sentry/run.sh --default-build "$bin/FreeFileSync.app/Contents/MacOS/FreeFileSync" "$bin/RealTimeSync.app/Contents/MacOS/RealTimeSync"
    for app in FreeFileSync RealTimeSync; do
        [ ! -e "$bin/$app.app/Contents/MacOS/crashpad_handler" ] || { echo "::error::$app.app ships crashpad_handler"; exit 1; }
    done
}

checkStarts()
{
    local work="$RUNNER_TEMP/start-check" syncTest="$RUNNER_TEMP/sync-bin/sync_test"
    skipIfNotRunnable "apps not started"
    .github/build/mac-runner.sh require-gui
    mkdir -p screenshots
    # the window counts (EXPECT_WINDOWS) as GitHub's runners show them: they replace the titles where those can't be read
    EXPECT_WINDOWS=2 .github/build/check-mac-app-starts.sh "$bin/FreeFileSync.app" '^About' "screenshots/FreeFileSync-first-start-$arch.png"

    mkdir -p "$work/left/sub" "$work/right"
    echo "new" > "$work/left/new.txt"
    echo "changed left" > "$work/left/sub/changed.txt"
    echo "old" > "$work/right/changed.txt"
    echo "only right" > "$work/right/only-right.txt"
    "$syncTest" --write-gui "$work/job.ffs_gui" "$work/left" "$work/right"
    "$syncTest" --write-global "$work/GlobalSettings.xml"
    EXPECT_WINDOWS=1 .github/build/check-mac-app-starts.sh "$bin/FreeFileSync.app" '(^| )FreeFileSync [0-9.]+' "screenshots/FreeFileSync-main-$arch.png" \
        "$work/job.ffs_gui" "$work/GlobalSettings.xml"

    # a crash reporting build (secret or dry run): with the welcome dialog seen but no answer stored, the first-start notice shows
    if [ "${SENTRY_BUILD:-}" = 1 ]; then
        "$syncTest" --write-global-unanswered "$work/GlobalSettings-unanswered.xml"
        EXPECT_WINDOWS=2 .github/build/check-mac-app-starts.sh "$bin/FreeFileSync.app" '^Crash reports$' "screenshots/FreeFileSync-crash-notice-$arch.png" \
            "$work/GlobalSettings-unanswered.xml"
    fi

    EXPECT_WINDOWS=1 .github/build/check-mac-app-starts.sh "$bin/RealTimeSync.app" '^RealTimeSync [0-9.]+' "screenshots/RealTimeSync-$arch.png"
}

checkBatch()
{
    local work="$RUNNER_TEMP/batch" start rc
    skipIfNotRunnable "batch run skipped"
    .github/build/mac-runner.sh require-gui # batch mode shows a progress window
    mkdir -p "$work/left/sub dir" "$work/right" "$work/logs" "$work/home"
    echo "a" > "$work/left/a.txt"
    echo "b" > "$work/left/sub dir/b é.txt"
    echo "deleted by mirror" > "$work/right/old.txt"
    "$RUNNER_TEMP/sync-bin/sync_test" --write-batch "$work/job.ffs_batch" "$work/left" "$work/right" "$work/logs"
    start=$SECONDS
    # by absolute path: mac-runner.sh cleanup finds a process that survives a cancelled run by its executable's path
    HOME="$work/home" gtimeout 300 "$PWD/$bin/FreeFileSync.app/Contents/MacOS/FreeFileSync" "$work/job.ffs_batch" && rc=0 || rc=$?
    echo "batch run: exit code $rc after $((SECONDS - start)) s"
    ls -l "$work/logs" || true
    [ "$rc" = 0 ] || { cat "$work"/logs/* 2>/dev/null || true; echo "::error::batch run ended with exit code $rc"; exit 1; }
    diff -r "$work/left" "$work/right"
    echo "batch run: right folder equals left folder"
}

case "$1" in
    bundles)            checkBundles ;;
    no-crash-reporting) checkNoCrashReporting ;;
    starts)             checkStarts ;;
    batch)              checkBatch ;;
    *)                  usage ;;
esac
