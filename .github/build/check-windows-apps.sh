#!/usr/bin/env bash
# Checks both Windows apps (CI), on Windows (Git Bash) or under Wine: each one starts, shows its main window without an error popup and ends
# cleanly (windows-start-check.exe), and FreeFileSync mirrors a folder in batch mode. Screenshots go into <screenshot folder>.
# A package with crash reporting (Bin/crashpad_handler.exe): also that a crash leaves a dump for the time when the user has answered, and with
# the answer "don't send" none, and that nothing is written to the registry. Nothing is sent: Tests/sentry has the tests with an endpoint.
# Usage: check-windows-apps.sh <folder> <screenshot folder> [runner...]     e.g. "check-windows-apps.sh apps shots wine"
#   <folder> holds the package (FreeFileSync-<version>-windows-x86_64.zip, package-windows.sh), which is unpacked into a folder with blanks and
#   non-ASCII characters, and windows-start-check.exe and sync_test.exe, whose --write-... options write the settings (Tests/sync/main.cpp): the first-start dialogs are
#   answered and the last update check is recent, or a dialog would cover the main window
set -euo pipefail
[ $# -ge 2 ] || { echo "usage: $0 <folder> <screenshot folder> [runner...]" >&2; exit 2; }
apps="$(cd "$1" && pwd)"; mkdir -p "$2"; shots="$(cd "$2" && pwd)"; shift 2
runner=("$@")
if [ ${#runner[@]} -gt 0 ]; then native() { winepath -w "$1"; }; else native() { cygpath -w "$1"; }; fi
export MSYS_NO_PATHCONV=1

unpacked="$apps/unpacked Ünï & 名前" # the apps have to cope with such a folder...
rm -rf "$unpacked"; mkdir -p "$unpacked"
zips=("$apps"/FreeFileSync-*-windows-x86_64.zip)
[ ${#zips[@]} -eq 1 ] && [ -f "${zips[0]}" ] || { echo "::error::no package in $apps"; exit 1; }
if command -v unzip > /dev/null; then unzip -q "${zips[0]}" -d "$unpacked"
else # Git Bash on Windows has none
    FFS_ZIP="$(native "${zips[0]}")" FFS_FOLDER="$(native "$unpacked")" powershell.exe -NoProfile -Command '$ErrorActionPreference = "Stop"; Expand-Archive -LiteralPath $env:FFS_ZIP -DestinationPath $env:FFS_FOLDER'
fi
install="$unpacked/FreeFileSync"
[ -x "$install/Bin/FreeFileSync_x64.exe" ] || chmod +x "$install"/*.exe "$install"/Bin/*.exe
if [ -f "$install/Bin/crashpad_handler.exe" ] && [ "${RUNNER_ENVIRONMENT:-}" != github-hosted ]; then
    # its apps would revoke the user's consent to crash reports and delete the kept ones, from the first start on
    echo "error: a package with crash reporting is only checked on machines of GitHub" >&2; exit 2
fi
echo "== package: $(basename "${zips[0]}"), $(find "$install" -type f | wc -l | tr -d ' ') files, $(du -sh "$install" | cut -f1)"

work="$apps/work & more" # ...and with such a one for the data
rm -rf "$work"; mkdir -p "$work/left/sub" "$work/right" "$work/log"
printf 'new\n'   > "$work/left/a.txt"
printf 'x & y\n' > "$work/left/sub/100% & more.txt"
printf 'old\n'   > "$work/right/gone.txt"
run() { ${runner[@]+"${runner[@]}"} "$@"; }

echo "== settings"
run "$apps/sync_test.exe" --write-global "$(native "$work")\\GlobalSettings.xml"
run "$apps/sync_test.exe" --write-gui    "$(native "$work")\\start.ffs_gui"   "$(native "$work/left")" "$(native "$work/right")"
run "$apps/sync_test.exe" --write-batch  "$(native "$work")\\mirror.ffs_batch" "$(native "$work/left")" "$(native "$work/right")" "$(native "$work/log")"

result=0
skipped=0
skip() { skipped=$((skipped + 1)); echo "SKIPPED: $1"; }
check() { run "$apps/windows-start-check.exe" "$@" || { result=1; echo "::error::start check failed: $2"; }; }
exe() { native "$install/Bin/$1_x64.exe"; }
launcher() { native "$install/$1.exe"; }

echo "== FreeFileSync, main window"
check --screenshot "$(native "$shots")\\FreeFileSync" '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" -Edit "$(native "$work")\\GlobalSettings.xml"
echo "== FreeFileSync, comparison result" # without -Edit it compares at once
ffs() { local shot="$1"; shift; check --screenshot "$(native "$shots")\\$shot" "$@"; }
ffs FreeFileSync-compared '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" "$(native "$work")\\GlobalSettings.xml"
echo "== FreeFileSync, dark mode"
sed 's/<ColorTheme Appearance="[^"]*"/<ColorTheme Appearance="Dark"/' "$work/GlobalSettings.xml" > "$work/dark.xml"
grep -q 'Appearance="Dark"' "$work/dark.xml" || { echo "::error::no color theme in the settings"; result=1; }
if [ ${#runner[@]} -eq 0 ]; then
    ffs FreeFileSync-dark '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" "$(native "$work")\\dark.xml"
    echo "== FreeFileSync, Windows switches from light to dark while it runs"
    ffs FreeFileSync-theme --switch-theme '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" "$(native "$work")\\GlobalSettings.xml"
else
    skip "dark mode (Wine has none)"
    skip "Windows switches from light to dark while FreeFileSync runs (Wine has no dark mode)"
fi
echo "== FreeFileSync, dialogs"
if [ ${#runner[@]} -eq 0 ]; then
for dialog in "Comparison settings" "Synchronization settings" "Options" "About" "Check for updates"; do
    ffs "FreeFileSync-dialog ${dialog%% *}" --command "^$dialog" '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" -Edit "$(native "$work")\\GlobalSettings.xml"
done
    ffs "FreeFileSync-dark-dialog" --command "^Synchronization settings" '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" -Edit "$(native "$work")\\dark.xml"
    echo "== FreeFileSync, synchronization in the main window; its progress dialog is minimized and restored"
    mkdir -p "$work/gui-left" "$work/gui-right"; printf 'x\n' > "$work/gui-left/a.txt"
    run "$apps/sync_test.exe" --write-gui "$(native "$work")\\gui-sync.ffs_gui" "$(native "$work/gui-left")" "$(native "$work/gui-right")"
    ffs FreeFileSync-sync --command "^Start synchronization" --minimize '^FreeFileSync [0-9.]+ |gui-sync' "$(exe FreeFileSync)" "$(native "$work")\\gui-sync.ffs_gui" "$(native "$work")\\GlobalSettings.xml"
    if [ -f "$work/gui-right/a.txt" ]; then echo "ok: the file was copied"; else echo "::error::the synchronization did not copy the file"; result=1; fi
else
    for dialog in "Comparison settings" "Synchronization settings" "Options" "About" "Check for updates" "Synchronization settings, dark" "progress of a synchronization"; do
        skip "dialog: $dialog (Wine: a program can't read the menu of another one)"
    done
fi
if [ ${#runner[@]} -gt 0 ]; then # Windows takes the scale of a system-DPI-aware program from the sign-in: can't be changed in a CI job. Wine: a registry value
    echo "== FreeFileSync, 150% scaling"
    setDpi() { run reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d "$1" /f > /dev/null; wineserver -k; wineserver --wait; }
    setDpi 144
    ffs FreeFileSync-150 '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" "$(native "$work")\\GlobalSettings.xml"
    setDpi 96
    echo "   (only the start is checked: whether the scaling is right has to be judged from the screenshot FreeFileSync-150)"
else
    skip "150% scaling (Windows: can't be changed in a CI job)"
fi
echo "== RealTimeSync, main window"
check --screenshot "$(native "$shots")\\RealTimeSync" 'RealTimeSync' "$(exe RealTimeSync)"
echo "== FreeFileSync, batch mode"
check --screenshot "$(native "$shots")\\Batch" --no-window --timeout 60 '-' "$(exe FreeFileSync)" "$(native "$work")\\mirror.ffs_batch" "$(native "$work")\\GlobalSettings.xml"
if diff -r "$work/left" "$work/right"; then echo "ok: the folders are equal"; else echo "::error::batch mode did not mirror the folder"; result=1; fi
ls "$work/log" | sed 's/^/   log: /'
grep -rilE 'error' "$work/log" | sed 's/^/::error::errors in the log /' | grep . && { cat "$work/log"/* | sed 's/<[^>]*>/ /g' | grep -v '^ *$' | head -40; result=1; } || true
echo "== FreeFileSync, error at the start: into the caller's stderr if there is one"
exitCode=0
run "$install/Bin/FreeFileSync_x64.exe" "$(native "$work")\\missing.ffs_batch" 2> "$work/stderr.txt" || exitCode=$?
if [ "$exitCode" -ne 0 ] && grep -q 'missing\.ffs_batch' "$work/stderr.txt"; then echo "ok: exit code $exitCode, $(grep -m 1 'missing\.ffs_batch' "$work/stderr.txt")"
else echo "::error::no message about the missing file in stderr, exit code $exitCode"; cat "$work/stderr.txt"; result=1; fi

echo "== launcher: arguments, exit code and redirected output pass through"
exitCode=0
run "$install/FreeFileSync.exe" "$(native "$work")\\missing.ffs_batch" 2> "$work/stderr.txt" || exitCode=$?
if [ "$exitCode" -eq 4 ] && grep -q 'missing\.ffs_batch' "$work/stderr.txt"; then echo "ok: exit code 4, and the message"; else echo "::error::launcher: exit code $exitCode"; cat "$work/stderr.txt"; result=1; fi
exitCode=0
run "$install/RealTimeSync.exe" "$(native "$work")\\wrong.txt" 2> "$work/stderr.txt" || exitCode=$?
if [ "$exitCode" -eq 4 ] && grep -q 'wrong\.txt' "$work/stderr.txt"; then echo "ok: the same for RealTimeSync"; else echo "::error::RealTimeSync's launcher: exit code $exitCode"; cat "$work/stderr.txt"; result=1; fi
printf 'newer\n' > "$work/left/by launcher.txt"
exitCode=0
run "$install/FreeFileSync.exe" "$(native "$work")\\mirror.ffs_batch" "$(native "$work")\\GlobalSettings.xml" || exitCode=$?
if [ "$exitCode" -eq 0 ] && [ -f "$work/right/by launcher.txt" ]; then echo "ok: a batch job, finished when the launcher ends"; else echo "::error::launcher, batch job: exit code $exitCode"; result=1; fi

echo "== start with an unreadable configuration in an invisible session: an exit code and a log file, no message box"
errorLogs() { if [ ${#runner[@]} -gt 0 ]; then find "${WINEPREFIX:-$HOME/.wine}/drive_c/users" -name 'ErrorLog *' 2> /dev/null; else find "$(cygpath "$APPDATA")/FreeFileSync" -name 'ErrorLog *' 2> /dev/null; fi | wc -l | tr -d ' '; }
printf 'no XML\n' > "$work/broken.ffs_batch"; cp "$work/broken.ffs_batch" "$work/broken.ffs_gui"; cp "$work/broken.ffs_batch" "$work/broken.ffs_real"
unattended() { # <description> <app> <configuration>
    echo "-- $1"
    local logsBefore; logsBefore=$(errorLogs)
    check --invisible-session --no-window --exit-code 4 --timeout 30 '-' "$(exe "$2")" "$(native "$work")\\$3"
    if [ "$(errorLogs)" -gt "$logsBefore" ]; then echo "ok: there is a log file"; else echo "::error::no log file about the failed start"; result=1; fi
}
unattended "batch job in an invisible session"    FreeFileSync broken.ffs_batch
unattended "FreeFileSync in an invisible session" FreeFileSync broken.ffs_gui
unattended "RealTimeSync in an invisible session" RealTimeSync broken.ffs_real
real() { printf '<?xml version="1.0" encoding="utf-8"?>\n<FreeFileSync XmlType="REAL" XmlFormat="2">\n<Directories><Item>%s</Item></Directories>\n<Delay>1</Delay>\n<Commandline>%s</Commandline>\n</FreeFileSync>\n' "$1" "$2"; }
real ""       "echo x" > "$work/no-folder.ffs_real"
real "C:\\" ""       > "$work/no-command.ffs_real"
real "C:\\" "cmd /c echo %change_path%" > "$work/refused.ffs_real"
unattended "RealTimeSync with a refused command" RealTimeSync refused.ffs_real
unattended "RealTimeSync without a folder"  RealTimeSync no-folder.ffs_real
unattended "RealTimeSync without a command" RealTimeSync no-command.ffs_real

echo "== the same in a visible session, e.g. a double-click in File Explorer: a message box, then the exit code"
check --screenshot "$(native "$shots")\\FreeFileSync-broken-batch" --no-window --message-box --exit-code 4 --timeout 30 '-' "$(exe FreeFileSync)" "$(native "$work")\\broken.ffs_batch"
# RealTimeSync shows its window for a broken .ffs_real, with a dialog about the error, as on the other platforms; the box is for what it can't open at all
check --screenshot "$(native "$shots")\\RealTimeSync-wrong-file" --no-window --message-box --exit-code 4 --timeout 30 '-' "$(exe RealTimeSync)" "$(native "$work")\\broken.txt"

echo "== RealTimeSync starts a batch job, whose post-sync command gets the name of the changed file"
# the name of the file runs a command if RealTimeSync, FreeFileSync or one of the cmd.exe between them inserts it as it is
hostile='a&md INJECTED&.txt'
xml() { printf '%s' "$1" | sed 's/&/\&amp;/g; s/</\&lt;/g; s/>/\&gt;/g; s/"/\&quot;/g'; }
mkdir -p "$work/watched"
run "$apps/sync_test.exe" --write-batch "$(native "$work")\\chain.ffs_batch" "$(native "$work/watched")" "$(native "$work/right")" "$(native "$work/log")" \
    "echo [%change_path%] >> \"$(native "$work")\\post-sync.txt\""
cat > "$work/chain.ffs_real" <<XML
<?xml version="1.0" encoding="utf-8"?>
<FreeFileSync XmlType="REAL" XmlFormat="2">
    <Directories>
        <Item>$(xml "$(native "$work/watched")")</Item>
    </Directories>
    <Delay>1</Delay>
    <Commandline>$(xml "\"$(launcher FreeFileSync)\" \"$(native "$work")\\chain.ffs_batch\" \"$(native "$work")\\GlobalSettings.xml\"")</Commandline>
</FreeFileSync>
XML
(cd "$work" && exec ${runner[@]+"${runner[@]}"} "$install/Bin/RealTimeSync_x64.exe" "$(native "$work")\\chain.ffs_real") & realTimeSync=$!
waitFor() { for _ in $(seq 60); do "$@" 2> /dev/null && return 0; sleep 0.5; done; return 1; } # 30 s
postSyncCount() { [ "$(grep -c . "$work/post-sync.txt")" -ge "$1" ]; }
if waitFor postSyncCount 1; then # RealTimeSync runs its command once at the start
    sleep 2 # watching again
    printf 'x\n' > "$work/watched/$hostile"
    waitFor postSyncCount 2 || true
    sleep 1
fi
kill "$realTimeSync" || true
wait "$realTimeSync" 2> /dev/null || true
sed 's/^/   post-sync command: /' "$work/post-sync.txt" || true
if grep -qF "$hostile" "$work/post-sync.txt" && [ -f "$work/right/$hostile" ]; then echo "ok: the post-sync command got the name"
else echo "::error::the post-sync command did not get the name of the changed file"; result=1; fi
echo "== RealTimeSync opens the batch job itself: it has to find FreeFileSync's launcher"
rm -f "$work/post-sync.txt"
(cd "$work" && exec ${runner[@]+"${runner[@]}"} "$install/Bin/RealTimeSync_x64.exe" "$(native "$work")\\chain.ffs_batch") & realTimeSync=$!
waitFor postSyncCount 1 || true # 10 s of idle time first, RealTimeSync's default
kill "$realTimeSync" || true
wait "$realTimeSync" 2> /dev/null || true
if [ -s "$work/post-sync.txt" ]; then echo "ok: the batch job ran"; else echo "::error::RealTimeSync did not run the batch job"; result=1; fi

if [ -f "$install/Bin/crashpad_handler.exe" ]; then
    if [ ${#runner[@]} -gt 0 ]; then appData="$(echo "${WINEPREFIX:-$HOME/.wine}"/drive_c/users/*/AppData/Roaming/FreeFileSync)"; else appData="$(cygpath "$APPDATA")/FreeFileSync"; fi
    dumps() { find "$appData/CrashReports/FreeFileSync/reports" -name '*.dmp' 2> /dev/null | wc -l | tr -d ' '; }
    dumpCountIs() { [ "$(dumps)" -eq "$1" ]; }
    # crash <settings> <segv or abort>: a batch job that crashes on purpose. Wine returns 0 for a program that another one (the handler) ended
    crash() { local exitCode=0; FFS_TEST_CRASH="$2" run "$install/Bin/FreeFileSync_x64.exe" "$(native "$work")\\mirror.ffs_batch" "$(native "$work")\\$1" 2> "$work/crash.txt" || exitCode=$?; echo "   $2: exit code $exitCode"; [ "$exitCode" -ne 0 ] || [ ${#runner[@]} -gt 0 ]; }
    failed() { echo "::error::$1; dumps: $(dumps)"; sed 's/^/   stderr: /' "$work/crash.txt"; ls -lR "$appData/CrashReports" | head -40; result=1; }
    rm -rf "$appData/CrashReports"
    echo "== crash reporting: crashes before the user has answered are kept"
    run "$apps/sync_test.exe" --write-global-unanswered "$(native "$work")\\unanswered.xml"
    if crash unanswered.xml segv && waitFor dumpCountIs 1 && crash unanswered.xml abort && waitFor dumpCountIs 2; then echo "ok: two dumps"; else failed "a crash left no dump"; fi
    echo "== crash reporting: with \"don't send\" the kept ones are deleted, and a crash leaves none"
    if crash GlobalSettings.xml segv && sleep 3 && dumpCountIs 0; then echo "ok: no dump"; else failed "there are dumps after \"don't send\""; fi
    if run reg query 'HKCU\Software\Microsoft\Windows\Windows Error Reporting\RuntimeExceptionHelperModules' 2> /dev/null | grep -i crashpad; then echo "::error::Crashpad registered a module in the registry"; result=1
    else echo "ok: nothing in the registry"; fi
fi

if find "$apps" "$PWD" -name INJECTED | grep .; then echo "::error::the name of a file was run as a command"; result=1; else echo "ok: the name was not run as a command"; fi
# the batch job that RealTimeSync started may still be ending: Windows doesn't remove the file of a running program
waitFor rm -rf "$work" "$unpacked" || echo "::warning::cannot remove $work or $unpacked"
echo "== apps: $([ $result -eq 0 ] && echo ok || echo FAILED), $skipped checks skipped"
exit $result
