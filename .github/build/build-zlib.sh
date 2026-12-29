#!/usr/bin/env bash
# Build zlib for Windows and install it into $FFS_DEPS_PREFIX (see common.sh). Linux and macOS use the system's zlib.
# One static zlib for everything that compresses: zen/zlib_wrap.cpp (upstream wants it to be the zlib wxWidgets links
# against), libssh2, libcurl and wxWidgets (--with-zlib=sys finds this one in the prefix).
# Usage: build-zlib.sh [version]   (or set ZLIB_VERSION)
set -euo pipefail
# shellcheck source=./common.sh
source "$(dirname -- "${BASH_SOURCE[0]}")/common.sh"

[ "$FFS_TARGET" = win-x86_64 ] || die "build-zlib.sh is for Windows targets; Linux and macOS builds use the system's zlib"

ZLIB_VERSION="${1:-${ZLIB_VERSION:-1.3.2}}"
NAME="zlib-$ZLIB_VERSION"

if is_installed "$NAME"; then
    log "$NAME already installed in $INSTALL_DIR"
    exit 0
fi

# not in Bugs.txt, so built unpatched; zlib.net keeps only the newest release, older ones move to its fossils folder
fetch_source "$NAME" "$NAME.tar.gz" "https://github.com/madler/zlib/releases/download/v$ZLIB_VERSION/$NAME.tar.gz https://zlib.net/fossils/$NAME.tar.gz" nopatch

# zlib's configure knows MinGW from CHOST (it takes AR and RANLIB from common.sh) and builds in its source tree, which
# fetch_source has just unpacked afresh; --static: libz.a and zlib.pc only, no zlib1.dll
cd "$SOURCE_DIR/$NAME"
CHOST="$AUTOCONF_HOST" ./configure --prefix="$INSTALL_DIR" --static
make -j "$JOBS" libz.a
make install
verify_target_arch "$INSTALL_DIR/lib/libz.a"
mark_installed "$NAME"
