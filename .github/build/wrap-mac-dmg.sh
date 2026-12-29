#!/usr/bin/env bash
# Wrap FreeFileSync.app and RealTimeSync.app into one drag-to-Applications disk image (CI job "DMG" in macos-build.yml; also
# runs locally on a Mac). Modelled on Musikku's scripts/wrap-mac-dmg.sh.
#   wrap-mac-dmg.sh <folder with FreeFileSync.app and RealTimeSync.app> <output.dmg>
# - The apps are copied into a staging folder; AppleDouble sidecars ("._*", left behind by copies through non-Apple file systems
#   or archive tools) and Finder detritus (com.apple.FinderInfo, resource forks) are removed first: codesign --strict rejects a
#   bundle that contains them, so they would break the seal for the user.
# - Layout: both apps and a link to /Applications, volume name "FreeFileSync <version>" (version from the app's Info.plist),
#   volume icon from FreeFileSync.icns; no background picture.
# - create-dmg (brew install create-dmg) lays out the Finder window. Where Finder cannot be scripted (CI runners sometimes
#   can't), or without create-dmg, the image is made with hdiutil alone: no window layout, but the volume icon
#   (.VolumeIcon.icns and the custom icon flag of the volume root, set on a read-write copy that is mounted inside the work
#   folder). The path taken is printed ("[wrap-mac-dmg] made with ...").
#   WRAP_DMG_NO_FINDER=1 skips create-dmg (straight to hdiutil): on a person's Mac, scripting Finder asks them for the
#   Automation permission in a dialog that would hold up the job, and create-dmg mounts its read-write image under /Volumes,
#   outside the job's folders (the self-hosted CI runner sets it). The hdiutil path mounts nothing outside the work folder.
# - Afterwards the image is mounted read-only: its content is listed and both apps must pass codesign --verify --strict.
# - macOS 27 deprecates hdiutil's create, attach, detach and convert in favor of "diskutil image" and "diskutil eject" and warns
#   about them unless -quiet is given. Where "diskutil image" exists, this script attaches images with diskutil (else hdiutil), and
#   it ejects them with "diskutil eject" on the disk the attach reported, only if diskutil calls it a disk image; it still
#   creates and converts them with hdiutil -quiet, because "diskutil image create" makes only APFS (or FAT) volumes, and an APFS
#   volume made by a new macOS is not known to open on the oldest one the apps support (13.3); the image stays HFS+ in UDZO.
#   create-dmg calls hdiutil itself, so its deprecation warnings remain on macOS 27.
set -euo pipefail
[ $# -eq 2 ] || { echo "usage: $0 <folder with FreeFileSync.app and RealTimeSync.app> <output.dmg>" >&2; exit 2; }
src="$1" out="$2"
for app in FreeFileSync RealTimeSync; do
    [ -d "$src/$app.app" ] || { echo "no $app.app in $src" >&2; exit 1; }
done
version="$(/usr/libexec/PlistBuddy -c 'Print :CFBundleShortVersionString' "$src/FreeFileSync.app/Contents/Info.plist")"
volName="FreeFileSync $version"
volIcon="$src/FreeFileSync.app/Contents/Resources/FreeFileSync.icns"

# every hdiutil and diskutil call has a time limit: when macOS's disk image service hangs, each would wait for minutes
here="$(cd "$(dirname "$0")" && pwd)"
limit() { "$here/time-limit.pl" "$@"; } # <seconds> <command>...: exit code 124 and a message if it ran out of time

# "diskutil image" (macOS 27+) in place of the hdiutil verbs that macOS 27 deprecates
if limit 60 diskutil image info --help >/dev/null 2>&1; then haveDiskutilImage=1; else haveDiskutilImage=0; fi
quiet() # run a command, show its output (progress lines, ...) only if it fails
{
    local log
    if ! log="$("$@" 2>&1)"; then echo "$log" >&2; return 1; fi
}
attachedDisk="" # whole disk of the image attached last (e.g. disk4), until it is detached
attachedImage="" # its image file; set before attaching: an attach that failed or ran out of time may have attached it all the same
attachImage() # <image> <mount point> readonly|readwrite: never under /Volumes, invisible in Finder; sets attachedDisk
{
    local out rc=0
    attachedImage="$1"
    if [ "$haveDiskutilImage" = 1 ]; then
        out="$(limit 60 diskutil image attach $([ "$3" = readonly ] && echo --readOnly) --nobrowse --mountPoint "$2" "$1" 2>&1)" || rc=$?
    else
        out="$(limit 60 hdiutil attach "-$3" -nobrowse -noautoopen -noverify -mountpoint "$2" "$1" 2>&1)" || rc=$? # not -quiet: lists the devices
    fi
    # the first line names the image's whole disk, also when attaching worked and mounting failed
    attachedDisk="$(printf '%s\n' "$out" | sed -nE 's#^/dev/(disk[0-9]+)([[:space:]].*)?$#\1#p' | head -n 1)"
    if [ "$rc" != 0 ]; then echo "$out" >&2; return "$rc"; fi
    [ -n "$attachedDisk" ] || { echo "[wrap-mac-dmg] attached $1, but no device in the output: $out" >&2; return 1; }
}
plistValue() # <key path> : from a plist on stdin, empty if missing
{
    plutil -extract "$1" raw -o - - 2>/dev/null || true
}
isMounted() # <folder>: something is mounted there (mount lists resolved paths: /private/var/..., not /var/...)
{
    local dir
    dir="$(cd "$1" 2>/dev/null && pwd -P)" || return 1
    mount | grep -qF " on $dir ("
}
isDiskImage() # <whole disk>: never eject anything else, e.g. a drive whose volume happens to be named like the image
{
    [ "$(limit 60 diskutil info -plist "$1" 2>/dev/null | plistValue BusProtocol)" = "Disk Image" ]
}
imageDiskOf() # <mount point>: the whole disk below the volume (e.g. disk4), for an APFS volume the disk of its container's physical store
{
    local disk store
    isMounted "$1" || return 1 #else diskutil would name the disk of the folder's own volume
    disk="$(limit 60 diskutil info -plist "$1" 2>/dev/null | plistValue ParentWholeDisk)"
    [ -n "$disk" ] || return 1
    store="$(limit 60 diskutil info -plist "$disk" 2>/dev/null | plistValue APFSPhysicalStores.0.APFSPhysicalStore)" # synthesized APFS container
    if [ -n "$store" ]; then
        disk="$(limit 60 diskutil info -plist "$store" 2>/dev/null | plistValue ParentWholeDisk)"
        [ -n "$disk" ] || return 1
    fi
    echo "$disk"
}
detachImage() # <mount point> [force]: unmount and eject the disk image mounted there (the one attachImage attached, else found
              # through the mount point); refuses a disk that is no disk image; fails with a message if it can't
{
    local disk="$attachedDisk"
    [ -n "$disk" ] || disk="$(imageDiskOf "$1")" || { echo "[wrap-mac-dmg] no disk image mounted at $1" >&2; return 1; }
    isDiskImage "$disk" || { echo "[wrap-mac-dmg] $disk (at $1) is not a disk image: left alone" >&2; return 1; }
    if [ "${2:-}" = force ] && isMounted "$1"; then quiet limit 60 diskutil unmount force "$1" || true; fi # the eject reports what is left
    # eject the disk, not the mount point: after an unmount the path is a plain folder diskutil can't resolve. "diskutil eject" also
    # detaches a disk image on the macOS versions without "diskutil image", in place of hdiutil detach
    quiet limit 60 diskutil eject "$disk" || { echo "[wrap-mac-dmg] could not eject $disk (mounted at $1)" >&2; return 1; }
    [ "$disk" != "$attachedDisk" ] || attachedDisk="" attachedImage=""
}

work="$(mktemp -d "$(t="${TMPDIR:-/tmp}"; echo "${t%/}")/wrap-mac-dmg.XXXXXX")" # explicit template (TMPDIR without its trailing slash): macOS 27's mktemp -d ignores TMPDIR
mountPoint=""
cleanup()
{
    if [ -n "$attachedDisk" ] || { [ -n "$mountPoint" ] && isMounted "$mountPoint"; }; then
        detachImage "${mountPoint:-$work}" force || echo "[wrap-mac-dmg] WARNING: the image ${attachedDisk:+$attachedDisk }mounted at $mountPoint may still be attached (diskutil list)" >&2
    fi
    # still set: a failed attach, or the detach above failed; by the image file (it prints what fails)
    if [ -n "$attachedImage" ]; then "$here/mac-runner.sh" detach-image "$attachedImage" >&2 || true; fi
    rm -rf "$work"
}
trap cleanup EXIT

staging="$work/staging"
mkdir -p "$staging"
for app in FreeFileSync RealTimeSync; do
    ditto "$src/$app.app" "$staging/$app.app" # keeps symlinks, permissions and extended attributes
done
find "$staging" -name '._*' -print -delete
xattr -cr "$staging" # FinderInfo/resource forks: "resource fork, Finder information, or similar detritus not allowed"
for app in FreeFileSync RealTimeSync; do
    codesign --verify --strict --verbose=2 "$staging/$app.app"
done

mkdir -p "$(dirname "$out")"
rm -f "$out"
# volumes named like the image: one already mounted (e.g. an earlier image the user has open) would make ours mount as "<name> 1";
# refuse rather than detach it. Between attempts, what is mounted under that name was mounted by this run (by create-dmg).
mountedLikeImage()
{
    local v
    for v in "/Volumes/$volName" "/Volumes/$volName "*; do
        if [ -e "$v" ]; then echo "$v"; fi
    done
}
if [ -n "$(mountedLikeImage)" ]; then
    # not ours to detach: e.g. a FreeFileSync image of the same version the user has open in Finder
    msg="a volume named like the image (\"$volName\") is already mounted: $(mountedLikeImage | tr '\n' ' ')- it is left alone; eject it in Finder, then run this again"
    if [ -n "${GITHUB_ACTIONS:-}" ]; then echo "::error::$msg"; else echo "$msg" >&2; fi
    exit 1
fi
detachOurs()
{
    local v
    while IFS= read -r v; do attachedDisk=""; detachImage "$v" force || echo "[wrap-mac-dmg] WARNING: could not detach $v" >&2; done < <(mountedLikeImage)
}

createDmg() # extra create-dmg options...
{
    limit 300 create-dmg --volname "$volName" --volicon "$volIcon" \
        --window-pos 200 120 --window-size 660 400 --icon-size 100 --text-size 13 \
        --icon FreeFileSync.app 150 170 --icon RealTimeSync.app 330 170 --app-drop-link 510 170 \
        --hdiutil-retries 10 "$@" "$out" "$staging"
}
# without the Finder window layout: hdiutil (and diskutil to attach) alone, with the volume icon; the read-write copy is mounted inside
# the work folder
hdiutilDmg()
{
    local rw="$work/rw.dmg" rwMount="$work/rw-mnt"
    ln -s /Applications "$staging/Applications"
    cp -X "$volIcon" "$staging/.VolumeIcon.icns"
    attachedImage="$rw" # "hdiutil create" attaches the image while it fills it: detached by cleanup() if this fails
    limit 180 hdiutil create -quiet -volname "$volName" -srcfolder "$staging" -fs HFS+ -format UDRW -ov "$rw"
    attachedImage=""
    mkdir -p "$rwMount"
    mountPoint="$rwMount" # detached by cleanup() if a step below fails
    attachImage "$rw" "$rwMount" readwrite
    # kHasCustomIcon (0x0400) in the Finder flags of the volume root: bytes 8-9 of its 32-byte FinderInfo
    xattr -wx com.apple.FinderInfo 0000000000000000040000000000000000000000000000000000000000000000 "$rwMount"
    detachImage "$rwMount"
    mountPoint=""
    limit 180 hdiutil convert -quiet "$rw" -format UDZO -ov -o "$out"
    rm -f "$rw"
}
method=""
if [ "${WRAP_DMG_NO_FINDER:-0}" = 1 ]; then
    echo "[wrap-mac-dmg] WRAP_DMG_NO_FINDER=1: without create-dmg and the Finder window layout" >&2
elif ! command -v create-dmg >/dev/null; then
    echo "[wrap-mac-dmg] create-dmg not installed (brew install create-dmg): without the Finder window layout" >&2
elif createDmg; then
    method="create-dmg"
else
    echo "[wrap-mac-dmg] create-dmg failed (Finder not scriptable?): without the Finder window layout" >&2
    rm -f "$out"; detachOurs
fi
if [ -z "$method" ]; then
    hdiutilDmg
    method="hdiutil (volume icon, no window layout)"
fi
echo "[wrap-mac-dmg] made with $method: $out"

#check: content and signatures as the user gets them
limit 180 hdiutil verify "$out" # not deprecated by macOS 27; "diskutil image" has no verify
mountPoint="$work/mnt"
mkdir -p "$mountPoint"
attachImage "$out" "$mountPoint" readonly
echo "[wrap-mac-dmg] content of $(basename "$out") ($volName):"
ls -la "$mountPoint"
[ -L "$mountPoint/Applications" ] || { echo "no Applications link in the image" >&2; exit 1; }
if leftovers="$(find "$mountPoint" -name '._*' | grep .)"; then echo "AppleDouble files in the image: $leftovers" >&2; exit 1; fi
for app in FreeFileSync RealTimeSync; do
    codesign --verify --strict --verbose=2 "$mountPoint/$app.app"
    echo "[wrap-mac-dmg] $app.app: $(lipo -archs "$mountPoint/$app.app/Contents/MacOS/$app"), signature valid"
done
detachImage "$mountPoint"
mountPoint=""
ls -lh "$out"
