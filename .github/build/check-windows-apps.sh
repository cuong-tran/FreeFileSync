#!/usr/bin/env bash
# Checks both Windows apps (CI), on Windows (Git Bash) or under Wine: each one starts, shows its main window without an error popup and ends
# cleanly (windows-start-check.exe), and FreeFileSync mirrors a folder in batch mode. Screenshots go into <screenshot folder>.
# Usage: check-windows-apps.sh <folder> <screenshot folder> [runner...]     e.g. "check-windows-apps.sh apps shots wine"
#   <folder> holds Bin/FreeFileSync_x64.exe, Bin/RealTimeSync_x64.exe, Resources/ (the layout of the official package), and next to them
#   windows-start-check.exe and sync_test.exe, whose --write-... options write the settings (Tests/sync/main.cpp): the first-start dialogs are
#   answered and the last update check is recent, or a dialog would cover the main window
set -euo pipefail
[ $# -ge 2 ] || { echo "usage: $0 <folder> <screenshot folder> [runner...]" >&2; exit 2; }
apps="$(cd "$1" && pwd)"; mkdir -p "$2"; shots="$(cd "$2" && pwd)"; shift 2
runner=("$@")
if [ ${#runner[@]} -gt 0 ]; then native() { winepath -w "$1"; }; else native() { cygpath -w "$1"; }; fi
export MSYS_NO_PATHCONV=1

work="$apps/work & more" # the apps have to cope with such a folder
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
exe() { native "$apps/Bin/$1_x64.exe"; }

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
run "$apps/Bin/FreeFileSync_x64.exe" "$(native "$work")\\missing.ffs_batch" 2> "$work/stderr.txt" || exitCode=$?
if [ "$exitCode" -ne 0 ] && grep -q 'missing\.ffs_batch' "$work/stderr.txt"; then echo "ok: exit code $exitCode, $(grep -m 1 'missing\.ffs_batch' "$work/stderr.txt")"
else echo "::error::no message about the missing file in stderr, exit code $exitCode"; cat "$work/stderr.txt"; result=1; fi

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
    <Commandline>$(xml "\"$(exe FreeFileSync)\" \"$(native "$work")\\chain.ffs_batch\" \"$(native "$work")\\GlobalSettings.xml\"")</Commandline>
</FreeFileSync>
XML
(cd "$work" && exec ${runner[@]+"${runner[@]}"} "$apps/Bin/RealTimeSync_x64.exe" "$(native "$work")\\chain.ffs_real") & realTimeSync=$!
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
if find "$apps" "$PWD" -name INJECTED | grep .; then echo "::error::the name of a file was run as a command"; result=1; else echo "ok: the name was not run as a command"; fi
rm -rf "$work"
echo "== apps: $([ $result -eq 0 ] && echo ok || echo FAILED), $skipped checks skipped"
exit $result
