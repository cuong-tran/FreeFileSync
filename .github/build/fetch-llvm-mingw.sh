#!/usr/bin/env bash
# Download the llvm-mingw toolchain for FFS_TARGET=win-x86_64 (clang, lld, libc++ and mingw-w64 for Windows with the UCRT,
# running on x86_64 Linux), verify it against the checksum in common.sh and unpack it to $FFS_BUILD_DIR/toolchains, where
# common.sh puts it on PATH for the Windows builds. Does nothing when that release is unpacked there already, or when
# FFS_LLVM_MINGW names a toolchain of one's own.
# Usage: fetch-llvm-mingw.sh   (the release is FFS_LLVM_MINGW_VERSION in common.sh, pinned with its checksum)
set -euo pipefail
FFS_TARGET="${FFS_TARGET:-win-x86_64}"
# shellcheck disable=SC2034 # read by common.sh
FFS_FETCHING_TOOLCHAIN=1 # common.sh: the toolchain need not be there yet
# shellcheck source=./common.sh
source "$(dirname -- "${BASH_SOURCE[0]}")/common.sh"

[ "$FFS_TARGET" = win-x86_64 ] || die "fetch-llvm-mingw.sh is for FFS_TARGET=win-x86_64, not $FFS_TARGET"

compiler="$LLVM_MINGW_DIR/bin/$AUTOCONF_HOST-clang"
if [ -n "${FFS_LLVM_MINGW:-}" ]; then
    [ -x "$compiler" ] || die "FFS_LLVM_MINGW=$FFS_LLVM_MINGW has no bin/$AUTOCONF_HOST-clang"
    log "Using the llvm-mingw in $LLVM_MINGW_DIR (FFS_LLVM_MINGW)"
    "$compiler" --version | sed -n 1p
    exit 0
fi

archive="$LLVM_MINGW_ARCHIVE_NAME.tar.xz"
expected="${KNOWN_SHA256[$archive]:-}"
[ -n "$expected" ] || die "no checksum for $archive in common.sh"
# the marker names the checksum of the archive the folder was unpacked from: a partly unpacked or other folder is replaced
marker="$LLVM_MINGW_DIR/.ffs-archive-sha256"
if [ -x "$compiler" ] && [ -f "$marker" ] && [ "$(cat "$marker")" = "$expected" ]; then
    log "$LLVM_MINGW_ARCHIVE_NAME already unpacked in $LLVM_MINGW_DIR"
else
    download_archive "$archive" "https://github.com/mstorsjo/llvm-mingw/releases/download/$FFS_LLVM_MINGW_VERSION/$archive"
    rm -rf "$LLVM_MINGW_DIR"
    mkdir -p "$(dirname -- "$LLVM_MINGW_DIR")"
    log "Unpacking $archive"
    tar xf "$ARCHIVE_DIR/$archive" -C "$(dirname -- "$LLVM_MINGW_DIR")"
    [ -x "$compiler" ] || die "$archive did not unpack to $LLVM_MINGW_DIR"
    echo "$expected" >"$marker"
fi
"$compiler" --version | sed -n 1p
