#!/usr/bin/env bash
# Build sentry-native (crash reporting for "make FFS_SENTRY=1") as static libraries with the Crashpad backend and the curl
# transport, for the current FFS_TARGET, into $FFS_SENTRY_PREFIX (see common.sh), plus the crashpad_handler executable that
# ships next to the apps. The C++ parts (Crashpad) are built with the same compiler and C++ library as the apps: CXX, and
# libc++ with STDLIB=libc++.
#
# The prefix also gets lib/pkgconfig/sentry-native.pc, which the makefiles use with FFS_SENTRY=1.
# Linux: against the libcurl pkg-config finds (the one in $FFS_DEPS_PREFIX after build.sh; the distribution's otherwise),
# which crashpad_handler also uses for its uploads. macOS: static, against the libcurl.a in $FFS_DEPS_PREFIX (only the
# sentry library uses it; crashpad_handler uploads with the system's NSURLSession). Windows: cross-compiled with llvm-mingw,
# static as well, against the libcurl.a and libz.a in $FFS_DEPS_PREFIX; crashpad_handler.exe uploads with the system's WinHTTP.
# Crashpad's assembler sources for Windows are MASM: the toolchain's llvm-ml takes them.
# Patches of ours against private data in the dumps: patches/sentry-native/crashpad-<linux|mac>-*.patch (see the README there), and the
# one for Windows below. The build stops if one doesn't apply or is missing.
# Usage: build-sentry-native.sh [version]   (or set SENTRY_NATIVE_VERSION)
set -euo pipefail
# shellcheck source=./common.sh
source "$(dirname -- "${BASH_SOURCE[0]}")/common.sh"

SENTRY_NATIVE_VERSION="${1:-${SENTRY_NATIVE_VERSION:-0.17.6}}"
NAME="sentry-$SENTRY_NATIVE_VERSION" # source folder and stamp; check_name allows one dash only
check_name "$NAME"
ARCHIVE="sentry-native-$SENTRY_NATIVE_VERSION.zip"

# own prefix and stamps (cached separately from the other libraries), locked like the deps prefix in common.sh;
# the dependency stamps (curl) are read from the deps prefix
mkdir -p "$SENTRY_PREFIX"
exec 7>"$SENTRY_PREFIX/.lock"
flock -n 7 || { log "Waiting for another build using $SENTRY_PREFIX"; flock 7; }
DEP_STAMP_DIR="$STAMP_DIR"
STAMP_DIR="$SENTRY_PREFIX/.stamps"

case "${STDLIB:-}" in
    "")     ;;
    libc++) export CXXFLAGS="-stdlib=libc++${CXXFLAGS:+ $CXXFLAGS}" LDFLAGS="-stdlib=libc++ $LDFLAGS" ;;
    *)      die "STDLIB must be empty or \"libc++\", not \"$STDLIB\"" ;;
esac

if [ "$FFS_TARGET" = linux ]; then
    pkg-config --exists libcurl || die "libcurl not found by pkg-config: run build.sh first (or install the distribution's libcurl dev package)"
    CURL_INCLUDE="$(pkg-config --variable=includedir libcurl)"
    CURL_LIB="$(pkg-config --variable=libdir libcurl)/libcurl.so"
    PC_REQUIRES="Requires: libcurl" # the apps link the same libcurl anyway
else
    # the static libcurl from build-curl.sh; not through pkg-config: its libcurl.pc requires a zlib.pc, but on macOS zlib is the SDK's
    CURL_INCLUDE="$INSTALL_DIR/include"
    CURL_LIB="$INSTALL_DIR/lib/libcurl.a"
    PC_REQUIRES="" # the app link adds libcurl and its dependencies itself
fi
[ -f "$CURL_LIB" ] || die "$CURL_LIB not found: run build.sh first"
DEPS=(curl)
HANDLER="$SENTRY_PREFIX/bin/crashpad_handler"
if [ "$FFS_TARGET" = win-x86_64 ]; then
    DEPS+=(zlib)
    HANDLER="$HANDLER.exe"
    export CFLAGS="$CFLAGS -DCURL_STATICLIB" # curl.h: not the functions of a DLL
fi

# our patches for this target's Crashpad, in sorted order; a file that no target would pick up is a mistake, not one to skip, and so is
# a target without a patch: its dumps would have the environment and the command line
case "$FFS_TARGET" in
    linux)   PATCH_OS=linux ;;
    macos-*) PATCH_OS=mac ;;
    *)       PATCH_OS="" ;; # Windows: the patch below
esac
PATCHES=()
PATCH_IDS="" # names and checksums
for patch in "$PATCH_DIR/sentry-native"/*; do
    case "$(basename "$patch")" in
        README.md) continue ;;
        crashpad-linux-?*.patch | crashpad-mac-?*.patch) ;;
        *) die "$patch: the name must be crashpad-<linux|mac>-<what>.patch" ;;
    esac
    [[ "$(basename "$patch")" == crashpad-"$PATCH_OS"-* ]] || continue
    PATCHES+=("$patch")
    PATCH_IDS+="$(basename "$patch") $(sha256sum <"$patch" | cut -d' ' -f1)"$'\n'
done
PATCH_IDS="${PATCH_IDS%$'\n'}"
[ -z "$PATCH_OS" ] || [ ${#PATCHES[@]} -gt 0 ] || die "no $PATCH_DIR/sentry-native/crashpad-$PATCH_OS-*.patch: never build without it"

# rebuilt when the libcurl changes: the stamp of the curl from build.sh is part of the install id, and .curl records which
# libcurl was used (the one in the deps prefix or the distribution's); and when one of our patches changes, which .patches records
if is_installed "$NAME" "${DEPS[@]}" && [ "$(cat "$SENTRY_PREFIX/.curl" 2>/dev/null)" = "$CURL_LIB" ] &&
    [ -f "$SENTRY_PREFIX/.patches" ] && [ "$(cat "$SENTRY_PREFIX/.patches")" = "$PATCH_IDS" ]; then
    log "$NAME already installed in $SENTRY_PREFIX"
    exit 0
fi
rm -f "$STAMP_DIR/sentry"-*

# the release asset bundles the submodules (crashpad, mini_chromium, ...) that GitHub's source archives lack; it has no
# top-level folder, so it is unpacked into one
download_archive "$ARCHIVE" "https://github.com/getsentry/sentry-native/releases/download/$SENTRY_NATIVE_VERSION/sentry-native.zip"
rm -rf "${SOURCE_DIR:?}/$NAME"
mkdir -p "$SOURCE_DIR/$NAME"
unzip -q "$ARCHIVE_DIR/$ARCHIVE" -d "$SOURCE_DIR/$NAME"
[ -f "$SOURCE_DIR/$NAME/CMakeLists.txt" ] || die "$ARCHIVE did not unpack to $SOURCE_DIR/$NAME"

for patch in ${PATCHES[@]+"${PATCHES[@]}"}; do
    log "Applying $(basename "$patch")"
    patch -d "$SOURCE_DIR/$NAME" -p1 --forward --batch --fuzz=0 <"$patch" || die "$(basename "$patch") does not match $NAME: port it, never build without it"
done

if [ "$FFS_TARGET" = win-x86_64 ]; then
    # Privacy: Crashpad for Windows copies strings of the process into every crash dump, without an option against it: the environment
    # block (user name, computer name, whatever is set there), the command line, the current directory, the window title. Taken out
    # here. The build stops if the patch doesn't match a new version; then look for new places too. Tests/sentry/check_minidump.py
    # looks for such texts in a real dump.
    log "Taking the strings of the process out of Crashpad's dumps"
    patch -d "$SOURCE_DIR/$NAME" -p1 --forward --batch --fuzz=0 <<'EOF' || die "the privacy patch does not match $NAME: port it, never build without it"
--- a/external/crashpad/snapshot/win/process_snapshot_win.cc
+++ b/external/crashpad/snapshot/win/process_snapshot_win.cc
@@ -430,26 +430,8 @@
   AddMemorySnapshot(
       peb_data.ProcessParameters, sizeof(process_parameters), &extra_memory_);
 
-  AddMemorySnapshotForUNICODE_STRING(
-      process_parameters.CurrentDirectory.DosPath, &extra_memory_);
-  AddMemorySnapshotForUNICODE_STRING(process_parameters.DllPath,
-                                     &extra_memory_);
-  AddMemorySnapshotForUNICODE_STRING(process_parameters.ImagePathName,
-                                     &extra_memory_);
-  AddMemorySnapshotForUNICODE_STRING(process_parameters.CommandLine,
-                                     &extra_memory_);
-  AddMemorySnapshotForUNICODE_STRING(process_parameters.WindowTitle,
-                                     &extra_memory_);
-  AddMemorySnapshotForUNICODE_STRING(process_parameters.DesktopInfo,
-                                     &extra_memory_);
-  AddMemorySnapshotForUNICODE_STRING(process_parameters.ShellInfo,
-                                     &extra_memory_);
-  AddMemorySnapshotForUNICODE_STRING(process_parameters.RuntimeData,
-                                     &extra_memory_);
-  AddMemorySnapshot(
-      process_parameters.Environment,
-      DetermineSizeOfEnvironmentBlock(process_parameters.Environment),
-      &extra_memory_);
+  // FreeFileSync: not the strings of the process parameters (current directory,
+  // command line, window title, environment block, ...): private data.
 
   // Walk the loader lock which is directly referenced by the PEB.
   ReadLock<Traits>(peb_data.LoaderLock, &extra_memory_);
EOF
fi

BUILD="$(fresh_build_dir sentry-native)"
TARGET_OPTIONS=()
if [[ "$FFS_TARGET" == macos-* ]]; then
    # one architecture and the deployment target from common.sh (crashpad's mig step reads OSX_ARCHITECTURES as well)
    TARGET_OPTIONS=(-DCMAKE_OSX_ARCHITECTURES="$TARGET_ARCH" -DCMAKE_OSX_DEPLOYMENT_TARGET="$MACOSX_DEPLOYMENT_TARGET")
elif [ "$FFS_TARGET" = win-x86_64 ]; then
    # Windows 10, like the apps; libraries and headers only from the prefix and the toolchain, never the Linux host's.
    # -static: crashpad_handler.exe and crashpad_wer.dll must not need libc++.dll and libunwind.dll; -s: no symbol table.
    # SENTRY_SCREENSHOT=none (the default for Windows is "windows"): what is on the screen never belongs into a report. Crashpad's
    # handler keeps code for it (hence GDI32), which runs only with its option --screenshot, passed for sentry's attach_screenshot.
    TARGET_OPTIONS=(
        -DCMAKE_SYSTEM_NAME=Windows
        -DCMAKE_SYSTEM_VERSION=10.0
        -DCMAKE_SYSTEM_PROCESSOR="$TARGET_ARCH"
        -DCMAKE_RC_COMPILER="$LLVM_MINGW_DIR/bin/$WINDRES"
        -DCMAKE_ASM_MASM_COMPILER="$LLVM_MINGW_DIR/bin/llvm-ml"
        -DCMAKE_ASM_MASM_FLAGS=-m64
        -DCMAKE_EXE_LINKER_FLAGS="$LDFLAGS -static -s"
        -DCMAKE_SHARED_LINKER_FLAGS="$LDFLAGS -static -s"
        -DCMAKE_FIND_ROOT_PATH="$INSTALL_DIR;$LLVM_MINGW_DIR/$AUTOCONF_HOST"
        -DCMAKE_FIND_ROOT_PATH_MODE_PROGRAM=NEVER
        -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY
        -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY
        -DCMAKE_FIND_ROOT_PATH_MODE_PACKAGE=ONLY
        -DZLIB_INCLUDE_DIR="$INSTALL_DIR/include"
        -DZLIB_LIBRARY="$INSTALL_DIR/lib/libz.a"
        -DSENTRY_SCREENSHOT=none
    )
    # the sources name some Windows headers as Windows' case-insensitive file system allows (<Windows.h>), but the toolchain's
    # files are lower-case: headers with those names that include the real ones
    CASE_HEADERS="$BUILD-headers"
    rm -rf "$CASE_HEADERS"
    mkdir -p "$CASE_HEADERS"
    while IFS= read -r header; do
        if [ -f "$LLVM_MINGW_DIR/$AUTOCONF_HOST/include/${header,,}" ] && [ ! -e "$LLVM_MINGW_DIR/$AUTOCONF_HOST/include/$header" ]; then
            echo "#include <${header,,}>" >"$CASE_HEADERS/$header"
            log "<$header>: ${header,,}"
        fi
    done < <(grep -rhE --include='*.h' --include='*.c' --include='*.cc' --include='*.cpp' '^[[:space:]]*#[[:space:]]*include[[:space:]]*<[^/>]*[A-Z][^/>]*>' \
        "$SOURCE_DIR/$NAME/src" "$SOURCE_DIR/$NAME/external/crashpad" | sed -E 's/.*<([^>]*)>.*/\1/' | sort -u)
    # not by changing CFLAGS and CXXFLAGS: they are part of the install id
    TARGET_OPTIONS+=(-DCMAKE_C_FLAGS="$CFLAGS -idirafter $CASE_HEADERS" -DCMAKE_CXX_FLAGS="$CXXFLAGS -idirafter $CASE_HEADERS")
fi
rm -rf "${SENTRY_PREFIX:?}/include" "${SENTRY_PREFIX:?}/lib" "${SENTRY_PREFIX:?}/bin"
cmake -S "$SOURCE_DIR/$NAME" -B "$BUILD" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_C_COMPILER="${CC:-cc}" \
    -DCMAKE_CXX_COMPILER="${CXX:-c++}" \
    -DCMAKE_INSTALL_PREFIX="$SENTRY_PREFIX" \
    -DCMAKE_INSTALL_LIBDIR=lib \
    -DSENTRY_BACKEND=crashpad \
    -DSENTRY_TRANSPORT=curl \
    -DSENTRY_BUILD_SHARED_LIBS=OFF \
    -DSENTRY_BUILD_TESTS=OFF \
    -DSENTRY_BUILD_EXAMPLES=OFF \
    -DSENTRY_ENABLE_INSTALL=ON \
    -DCRASHPAD_ZLIB_SYSTEM=ON \
    -DCURL_INCLUDE_DIR="$CURL_INCLUDE" \
    -DCURL_LIBRARY="$CURL_LIB" \
    ${TARGET_OPTIONS[@]+"${TARGET_OPTIONS[@]}"}
cmake --build "$BUILD" -j "$JOBS"
cmake --install "$BUILD"

[ -x "$HANDLER" ] || die "$(basename "$HANDLER") was not installed into $SENTRY_PREFIX/bin"

# link order of the static libraries (from the exported CMake targets in lib/cmake/sentry): sentry, its unwinder (Linux),
# then crashpad's client and what that needs. The required ones must exist; unwind and compat only on some platforms.
LIBS=()
REQUIRED=()
for lib in sentry unwind crashpad_client crashpad_util crashpad_mpack crashpad_compat mini_chromium; do
    [ "$FFS_TARGET $lib" != "win-x86_64 crashpad_compat" ] || continue # only headers there: an archive without objects
    if [ -f "$SENTRY_PREFIX/lib/lib$lib.a" ]; then
        LIBS+=("-l$lib")
        REQUIRED+=("$SENTRY_PREFIX/lib/lib$lib.a")
    elif [[ "$lib" != unwind && "$lib" != crashpad_compat ]]; then
        die "lib$lib.a was not installed into $SENTRY_PREFIX/lib"
    fi
done
verify_target_arch "$HANDLER" "${REQUIRED[@]}"

if [ "$FFS_TARGET" = linux ]; then
    SYS_LIBS="-lz -ldl -lrt -lpthread"
elif [ "$FFS_TARGET" = win-x86_64 ]; then
    # libcurl and what it needs come from the app's own link flags, as on macOS
    SYS_LIBS="-lz -ldbghelp -lshlwapi -lversion -lsynchronization -lrpcrt4 -lwinhttp -luser32 -ladvapi32"
else
    SYS_LIBS="-lz -framework Foundation -framework Security -framework IOKit -framework CoreFoundation -lbsm"
fi
mkdir -p "$SENTRY_PREFIX/lib/pkgconfig"
cat >"$SENTRY_PREFIX/lib/pkgconfig/sentry-native.pc" <<EOF
prefix=$SENTRY_PREFIX
libdir=\${prefix}/lib
includedir=\${prefix}/include
handler=\${prefix}/bin/$(basename "$HANDLER")

Name: sentry-native
Description: sentry-native $SENTRY_NATIVE_VERSION, static, Crashpad backend, curl transport (built by .github/build/build-sentry-native.sh)
Version: $SENTRY_NATIVE_VERSION
$PC_REQUIRES
Cflags: -I\${includedir} -DSENTRY_BUILD_STATIC
Libs: -L\${libdir} ${LIBS[*]} $SYS_LIBS
EOF
cat "$SENTRY_PREFIX/lib/pkgconfig/sentry-native.pc"

if [ "$FFS_TARGET" = win-x86_64 ]; then
    # a small program shows that the .pc files name everything the static libraries need
    log "Linking a test program"
    cat >"$BUILD/link-test.c" <<'EOF'
#include <sentry.h>
int main(void)
{
    sentry_options_t* options = sentry_options_new();
    sentry_options_set_handler_path(options, "crashpad_handler.exe");
    return sentry_init(options) + sentry_close();
}
EOF
    read -r -a LINK_FLAGS <<<"$(PKG_CONFIG_LIBDIR="$SENTRY_PREFIX/lib/pkgconfig:$INSTALL_DIR/lib/pkgconfig" pkg-config --static --libs sentry-native libcurl)"
    "$CC" -c -I"$SENTRY_PREFIX/include" -DSENTRY_BUILD_STATIC "$BUILD/link-test.c" -o "$BUILD/link-test.o"
    "$CXX" -static "$BUILD/link-test.o" "${LINK_FLAGS[@]}" -o "$BUILD/link-test.exe"
fi

echo "$CURL_LIB" >"$SENTRY_PREFIX/.curl"
echo "$PATCH_IDS" >"$SENTRY_PREFIX/.patches"
mark_installed "$NAME" "${DEPS[@]}"
