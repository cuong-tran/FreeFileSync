#!/usr/bin/env bash
# Packs the Windows apps built by "make TARGET_OS=win all" (both makefiles) into <output folder>/FreeFileSync-<version>-windows-x86_64.zip,
# on Linux, in the layout of the official package:
#   FreeFileSync/FreeFileSync.exe, RealTimeSync.exe      launchers (FreeFileSync/Source/win/launcher.cpp)
#   FreeFileSync/Bin/FreeFileSync_x64.exe, RealTimeSync_x64.exe
#   FreeFileSync/Resources/                              with cacert.pem: libcurl needs it besides the certificates Windows has fetched so far
#   FreeFileSync/License.txt, ThirdPartyLicenses.txt
# With FFS_SENTRY=1 (apps built with crash reporting): also FreeFileSync/Bin/crashpad_handler.exe, and its licenses in ThirdPartyLicenses.txt.
#   The apps' debug files (<app>_x64.pdb) and the executables as shipped go into .build/debug-files (FFS_BUILD_DIR: another .build) for
#   "sentry-cli debug-files upload", never into the zip. crashpad_handler.exe has none: it is linked without symbols.
# Fails if a program imports a DLL that isn't part of Windows, contains a path of this checkout, or if a file is missing; if there is any
# DLL in the package, above all crashpad_wer.dll (sentry-native would register it in the user's registry, which a portable package must
# not write to); and if the apps have crash reporting without FFS_SENTRY=1 or the other way round.
# Usage: package-windows.sh <output folder>      prints the zip's path as the last line
set -euo pipefail
[ $# -eq 1 ] || { echo "usage: $0 <output folder>" >&2; exit 2; }
here="$(cd "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
root="$(cd "$here/../.." && pwd)"
mkdir -p "$1"; out="$(cd "$1" && pwd)"
build="$root/FreeFileSync/Build"
die() { echo "error: $*" >&2; exit 1; }

version="$(sed -n 's/^const char ffsVersion\[\] = "\([^"]*\)".*/\1/p' "$root/FreeFileSync/Source/version/version.h")"
[ -n "$version" ] || die "ffsVersion not found in version.h"
zip="$out/FreeFileSync-$version-windows-x86_64.zip"

work="$(mktemp -d)"; trap 'rm -rf "$work"' EXIT
stage="$work/FreeFileSync"
mkdir -p "$stage/Bin"
cp "$build/FreeFileSync.exe" "$build/RealTimeSync.exe" "$stage/"
cp "$build/Bin/FreeFileSync_x64.exe" "$build/Bin/RealTimeSync_x64.exe" "$stage/Bin/"
cp -r "$build/Resources" "$stage/"
rm -f "$stage"/Resources/Gtk3Styles*.css # Linux only
[ -f "$stage/Resources/Animal.dat" ] || cp "$here/resources/Animal.dat" "$stage/Resources/" # missing in upstream's source package: resources/README.md
sed 's/\r*$/\r/' "$root/License.txt" > "$stage/License.txt" # line breaks for Notepad of older Windows versions
licenses=("$here/resources/third-party-licenses-windows.txt")
apps=("$stage"/*.exe "$stage"/Bin/*.exe)
case "${FFS_SENTRY:-}" in
    1)  licenses+=("$here/resources/third-party-licenses-windows-sentry.txt")
        for exe in "$stage"/Bin/*.exe; do
            grep -qaF 'sentry.native' "$exe" || die "FFS_SENTRY=1, but $(basename "$exe") was built without crash reporting"
        done
        debugDir="${FFS_BUILD_DIR:-$root/.build}/debug-files"
        rm -rf "$debugDir"
        mkdir -p "$debugDir"
        for exe in "$stage"/Bin/*.exe; do
            pdb="$(basename "$exe" .exe).pdb"
            [ -s "$build/Bin/$pdb" ] || die "$pdb is missing (FFS_SENTRY=1 builds make it)"
            cp "$exe" "$build/Bin/$pdb" "$debugDir/"
            "$here/windows-report.sh" check-pdb "$debugDir/$(basename "$exe")" "$debugDir/$pdb" || die "$pdb does not belong to $(basename "$exe")"
        done
        cp "$build/Bin/crashpad_handler.exe" "$stage/Bin/" ;;
    "") "$root/Tests/sentry/run.sh" --default-build "${apps[@]}" ;; # no Sentry code, no DSN
    *)  die "FFS_SENTRY must be empty or 1, not \"$FFS_SENTRY\"" ;;
esac
awk 'FNR == 1 && NR > 1 { print "" } { print }' "${licenses[@]}" | sed 's/\r*$/\r/' > "$stage/ThirdPartyLicenses.txt"

resources="$(git -C "$root" ls-files FreeFileSync/Build/Resources)" # all that upstream ships, and Animal.dat
[ -n "$resources" ] || die "git ls-files knows no resources"
while IFS= read -r file; do
    file="${file#FreeFileSync/Build/Resources/}"
    case "$file" in Gtk3Styles*.css) continue ;; esac # removed above
    [ -s "$stage/Resources/$file" ] || die "Resources/$file is missing"
done <<< "$resources"$'\nAnimal.dat'
for exe in "$stage"/*.exe "$stage"/Bin/*.exe; do
    "$here/windows-report.sh" check-imports "$exe"
    # of our checkout; other paths are those of the machine that built llvm-mingw's own libraries
    if grep -qaF -e "$root" "$exe"; then die "$(basename "$exe") contains a path of the build machine: $root"; fi
done

dlls="$(find "$stage" -iname '*.dll')"
[ -z "$dlls" ] || die "DLLs in the package: $dlls"
pdbs="$(find "$stage" -iname '*.pdb')"
[ -z "$pdbs" ] || die "debug files in the package: $pdbs"

find "$stage" -exec touch -h -d "@${SOURCE_DATE_EPOCH:-$(git -C "$root" log -1 --format=%ct)}" {} + # the same files give the same zip
rm -f "$zip"
(cd "$work" && find FreeFileSync -type f | LC_ALL=C sort | TZ=UTC zip -q -9 -X "$zip" -@)
unzip -l "$zip"
echo "size: $(stat -c %s "$zip") bytes, SHA-256: $(sha256sum "$zip" | cut -d' ' -f1)"
echo "$zip"
