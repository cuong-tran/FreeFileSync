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
if [ ${#runner[@]} -eq 0 ]; then # Wine has no dark mode
    ffs FreeFileSync-dark '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" "$(native "$work")\\dark.xml"
fi
if [ ${#runner[@]} -eq 0 ]; then # Wine: a program can't read the menu of another one
echo "== FreeFileSync, dialogs"
for dialog in "Comparison settings" "Synchronization settings" "Options" "About" "Check for updates"; do
    ffs "FreeFileSync-dialog ${dialog%% *}" --command "^$dialog" '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" -Edit "$(native "$work")\\GlobalSettings.xml"
done
    ffs "FreeFileSync-dark-dialog" --command "^Synchronization settings" '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" -Edit "$(native "$work")\\dark.xml"
fi
if [ ${#runner[@]} -gt 0 ]; then # Windows takes the scale of a system-DPI-aware program from the sign-in: can't be changed in a CI job. Wine: a registry value
    echo "== FreeFileSync, 150% scaling"
    setDpi() { run reg add 'HKCU\Control Panel\Desktop' /v LogPixels /t REG_DWORD /d "$1" /f > /dev/null; wineserver -k; wineserver --wait; }
    setDpi 144
    ffs FreeFileSync-150 '^FreeFileSync [0-9.]+ |start' "$(exe FreeFileSync)" "$(native "$work")\\start.ffs_gui" "$(native "$work")\\GlobalSettings.xml"
    setDpi 96
fi
echo "== RealTimeSync, main window"
check --screenshot "$(native "$shots")\\RealTimeSync" 'RealTimeSync' "$(exe RealTimeSync)"
echo "== FreeFileSync, batch mode"
check --screenshot "$(native "$shots")\\Batch" --no-window --timeout 60 '-' "$(exe FreeFileSync)" "$(native "$work")\\mirror.ffs_batch" "$(native "$work")\\GlobalSettings.xml"
if diff -r "$work/left" "$work/right"; then echo "ok: the folders are equal"; else echo "::error::batch mode did not mirror the folder"; result=1; fi
ls "$work/log" | sed 's/^/   log: /'
grep -rilE 'error' "$work/log" | sed 's/^/::error::errors in the log /' | grep . && { cat "$work/log"/* | sed 's/<[^>]*>/ /g' | grep -v '^ *$' | head -40; result=1; } || true
rm -rf "$work"
exit $result
