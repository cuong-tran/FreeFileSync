#!/usr/bin/env bash
# Packs the Windows apps built by "make TARGET_OS=win all" (both makefiles) into <output folder>/FreeFileSync-<version>-windows-x86_64.zip,
# on Linux, in the layout of the official package:
#   FreeFileSync/FreeFileSync.exe, RealTimeSync.exe      launchers (FreeFileSync/Source/win/launcher.cpp)
#   FreeFileSync/Bin/FreeFileSync_x64.exe, RealTimeSync_x64.exe
#   FreeFileSync/Resources/                              with cacert.pem: libcurl needs it besides the certificates Windows has fetched so far
#   FreeFileSync/License.txt, ThirdPartyLicenses.txt
# Fails if a program imports a DLL that isn't part of Windows, contains a path of this checkout, or if a file is missing.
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
sed 's/\r*$/\r/' "$here/resources/third-party-licenses-windows.txt" > "$stage/ThirdPartyLicenses.txt"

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

find "$stage" -exec touch -h -d "@${SOURCE_DATE_EPOCH:-$(git -C "$root" log -1 --format=%ct)}" {} + # the same files give the same zip
rm -f "$zip"
(cd "$work" && find FreeFileSync -type f | LC_ALL=C sort | TZ=UTC zip -q -9 -X "$zip" -@)
unzip -l "$zip"
echo "size: $(stat -c %s "$zip") bytes, SHA-256: $(sha256sum "$zip" | cut -d' ' -f1)"
echo "$zip"
