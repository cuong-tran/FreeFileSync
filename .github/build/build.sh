#!/usr/bin/env bash
# Build all libraries FreeFileSync needs patched or newer than distros ship, in dependency order.
# Each step is skipped if that version (with the current patch) is already installed. With FFS_SENTRY=1 also sentry-native.
# FFS_TARGET=win-x86_64 first fetches the llvm-mingw toolchain and builds zlib, which Windows doesn't have.
set -euo pipefail
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" &>/dev/null && pwd)"

if [ "${FFS_TARGET:-}" = win-x86_64 ]; then
    [ "${FFS_SENTRY:-}" != 1 ] || { echo "error: FFS_SENTRY=1 is not supported for Windows yet (M4 step 5 of docs/PORTING_PLAN.md)" >&2; exit 1; }
    "$SCRIPT_DIR/fetch-llvm-mingw.sh"
    "$SCRIPT_DIR/build-zlib.sh" # Windows only; Linux and macOS use the system's zlib
fi
"$SCRIPT_DIR/build-openssl.sh"
"$SCRIPT_DIR/build-libssh2.sh" # needs OpenSSL
if [[ "${FFS_TARGET:-}" == macos-* || "${FFS_TARGET:-}" == win-* || ( -z "${FFS_TARGET:-}" && "$(uname -s)" = Darwin ) ]]; then
    "$SCRIPT_DIR/build-libidn2.sh" # macOS and Windows only; Linux uses the distribution's libidn2
fi
"$SCRIPT_DIR/build-curl.sh"    # needs OpenSSL and libssh2 (and libidn2 on macOS and Windows)
"$SCRIPT_DIR/build-wxwidgets.sh"
if [ "${FFS_SENTRY:-}" = 1 ]; then
    "$SCRIPT_DIR/build-sentry-native.sh" # crash reporting, only for FFS_SENTRY=1 builds; needs libcurl
fi
