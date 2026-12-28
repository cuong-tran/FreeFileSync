#!/usr/bin/env bash
# Reports and checks for the Windows port (FFS_TARGET=win-x86_64), run by the Windows build workflow on a Linux host with the
# llvm-mingw toolchain from fetch-llvm-mingw.sh. "toolchain" is informational and never fails; "zen-compile" is the work list
# of the port and fails while a zen/ file doesn't compile; "check-exe" builds the toolchain check program, "net-check-exe" the
# one for zen's network code.
#
# Usage: windows-report.sh toolchain
#            Compiler, C++ library and mingw-w64 versions, the Windows version and C runtime the headers target, which of
#            -std=c++26 and -std=c++2c the compiler accepts, which C++ library features compile and link, and a syntax check
#            of the zen headers that have no platform-specific includes.
#        windows-report.sh zen-compile <deps prefix>
#            Syntax-checks every zen/*.cpp (except crash_report_sentry.cpp, built only with FFS_SENTRY=1, and the macOS-only
#            *_mac.cpp) and zen/socket.h for Windows x64 against the libraries in <deps prefix>, with the makefiles' clang warning flags. Prints all errors
#            of every file (no -Wfatal-errors), then a work list: per file its first error, and the distinct errors and
#            missing headers with the files they occur in. Exit code 1 if a file doesn't compile.
#        windows-report.sh check-exe <deps prefix> <output.exe>
#            Builds .github/build/windows-check.cpp, a console program that links all libraries in the prefix statically
#            and checks at run time that they and the C++ library work (see the file); run it under Wine or on Windows.
#        windows-report.sh net-check-exe <deps prefix> <output.exe>
#            Builds .github/build/windows-net-check.cpp with the zen/ files it needs: checks zen's sockets, HTTP and OpenSSL code
#            at run time.
#
# The toolchain is the one fetch-llvm-mingw.sh unpacks into the work area (FFS_LLVM_MINGW, FFS_BUILD_DIR as in common.sh,
# which is read, not sourced: sourcing takes the build locks); CXX overrides the compiler.
set -uo pipefail

ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." &>/dev/null && pwd)"
HOST=x86_64-w64-mingw32
LLVM_MINGW_VERSION="$(sed -nE 's/^FFS_LLVM_MINGW_VERSION=([0-9]+).*/\1/p' "$ROOT/.github/build/common.sh")"
LLVM_MINGW_DIR="${FFS_LLVM_MINGW:-${FFS_BUILD_DIR:-$ROOT/.build}/toolchains/llvm-mingw-$LLVM_MINGW_VERSION-ucrt-ubuntu-22.04-x86_64}"
export PATH="$LLVM_MINGW_DIR/bin:$PATH"
CXX="${CXX:-$HOST-clang++}"
command -v "$CXX" >/dev/null || { echo "error: $CXX not found (run .github/build/fetch-llvm-mingw.sh first)" >&2; exit 2; }

# the Windows target macros (Windows 10 API, Unicode, no min/max macros): one definition for all Windows compiles, in platform.mk
read -r -a WIN_TARGET_FLAGS <<<"$(sed -nE 's/^winTargetFlags := (.*)$/\1/p' "$ROOT/FreeFileSync/Source/platform.mk")"
[ ${#WIN_TARGET_FLAGS[@]} -gt 0 ] || { echo "error: no winTargetFlags in FreeFileSync/Source/platform.mk" >&2; exit 2; }

# same language and warning flags as the makefiles' clang block
BASE_FLAGS=("${WIN_TARGET_FLAGS[@]}" -fsyntax-only -I"$ROOT" -I"$ROOT/zenXml" -include zen/i18n.h -DWXINTL_NO_GETTEXT_MACRO -DNDEBUG
    -Wall -Wfatal-errors -Wshadow -Wmissing-include-dirs -Wswitch-enum -Wcast-align -Wnon-virtual-dtor -Wimplicit-fallthrough -Wundef -Wpedantic -Wredundant-decls
    -Wno-unused-function -Wno-deprecated-enum-enum-conversion -Wtautological-overlap-compare -Wno-potentially-evaluated-expression
    -Wno-unused-const-variable -Wno-unused-lambda-capture)

# std_flag: the first of -std=c++26 and -std=c++2c the compiler accepts
std_flag() {
    local std
    for std in c++26 c++2c; do
        if echo 'int main() {}' | "$CXX" -std="$std" -x c++ -fsyntax-only - 2>/dev/null; then echo "-std=$std"; return; fi
    done
    echo "-std=c++2b"
}

# macro_value <name> <header>: the value of a predefined or header macro for the target ("(not defined)" otherwise)
macro_value() {
    # the compiler's macro list is captured first and searched as a whole: a reader that stops early (awk's exit, grep -q)
    # could end the compiler with SIGPIPE
    local macros line value
    macros="$(printf '#include <%s>\n' "$2" | "$CXX" -std=c++2c -x c++ -dM -E - 2>/dev/null)"
    line="$(awk -v m="$1" '$1 == "#define" && $2 == m { print; exit }' <<<"$macros")"
    if [ -z "$line" ]; then echo "(not defined)"; return; fi
    value="${line#"#define $1"}"
    value="${value#"${value%%[![:space:]]*}"}" # trimmed: a macro defined without a value leaves blanks
    echo "${value:-(defined)}"
}

# standard headers zen code commonly gets transitively from libstdc++ (as in macos-report.sh)
STD_INCLUDES=()
for header in type_traits utility cstdlib cmath cstring cstdint limits memory string string_view vector algorithm functional; do
    STD_INCLUDES+=(-include "$header")
done

# probe_compile <log> <std flag> <file> <extra flags...>: syntax-check a .cpp, or a header on its own; true without errors.
# The extra flags come first, so that pre-included headers precede the makefiles' forced zen/i18n.h.
probe_compile() {
    local log="$1" std="$2" file="$3"
    shift 3
    if [[ "$file" == *.h ]]; then
        (cd "$ROOT" && "$CXX" "$std" "$@" "${BASE_FLAGS[@]}" -x c++ -include "$file" /dev/null) >"$log" 2>&1
    else
        (cd "$ROOT" && "$CXX" "$std" "$@" "${BASE_FLAGS[@]}" "$file") >"$log" 2>&1
    fi
    ! grep -q 'error:' "$log"
}

toolchain_report() {
    # code without platform-specific includes, as in macos-report.sh: it compiles on Linux and macOS, so a failure here is
    # a gap of the Windows toolchain (json.h needs utf.h first, as everywhere)
    local probeFiles=(zen/string_tools.h zen/utf.h zen/base64.h zen/crc.h zen/stl_tools.h zen/string_base.h zen/ring_buffer.h
                      zen/format_unit.h zen/time.h zen/zstring.h zen/scope_guard.h zen/globals.h zen/thread.h zen/legacy_compiler.cpp)
    # C++ library features, each compiled and linked statically (the link catches functions libc++ declares but its
    # Windows build doesn't have)
    local features=(
        'to_chars(double)|#include <charconv>
int main() { char b[64]; (void)std::to_chars(b, b + 64, 1.5); }'
        'from_chars(double)|#include <charconv>
int main() { char b[64] = "1.5"; double d = 0; (void)std::from_chars(b, b + 3, d); }'
        'filesystem|#include <filesystem>
int main() { (void)std::filesystem::temp_directory_path(); }'
        'format|#include <format>
int main() { (void)std::format("{} {}", 42, 1.5); }'
        'print|#include <print>
int main() { std::print("{}\n", 42); }'
        'jthread/stop_token|#include <thread>
int main() { std::jthread t([](std::stop_token) {}); }'
        'shared_mutex|#include <shared_mutex>
int main() { std::shared_mutex m; m.lock_shared(); m.unlock_shared(); }'
        'chrono time zones (tzdb)|#include <chrono>
int main() { (void)std::chrono::current_zone(); }'
        'stacktrace|#include <stacktrace>
int main() { (void)std::stacktrace::current(); }'
        'expected|#include <expected>
int main() { std::expected<int, int> e = 1; return *e - 1; }'
    )
    local std file log feature fname code
    echo "llvm-mingw $LLVM_MINGW_VERSION in $LLVM_MINGW_DIR"
    echo "$("$CXX" --version | sed -n 1p), target $("$CXX" -dumpmachine)"
    echo "libc++: $(macro_value _LIBCPP_VERSION version)"
    echo "mingw-w64: $(macro_value __MINGW64_VERSION_MAJOR windows.h).$(macro_value __MINGW64_VERSION_MINOR windows.h).$(macro_value __MINGW64_VERSION_BUGFIX windows.h)"
    echo "_WIN32_WINNT (oldest Windows the headers target by default): $(macro_value _WIN32_WINNT windows.h)"
    echo "C runtime: __MSVCRT_VERSION__ $(macro_value __MSVCRT_VERSION__ windows.h) (0xE00: UCRT), _UCRT $(macro_value _UCRT windows.h)"
    echo "linker: $("$HOST-ld" --version 2>&1 | sed -n 1p)"
    echo "resource compiler: $("$HOST-windres" --version 2>&1 | sed -n 1p)"
    for std in c++26 c++2c; do
        if echo 'int main() {}' | "$CXX" -std="$std" -x c++ -fsyntax-only - 2>/dev/null; then echo "-std=$std: accepted"; else echo "-std=$std: rejected"; fi
    done
    std="$(std_flag)"
    echo "zen probe ($std; after a failure again with common standard headers pre-included, which separates a missing #include from a gap of the toolchain):"
    log="$(mktemp)"
    for file in "${probeFiles[@]}" zen/json.h; do
        local extra=()
        [ "$file" = zen/json.h ] && extra=(-include zen/utf.h)
        if probe_compile "$log" "$std" "$file" ${extra[@]+"${extra[@]}"}; then
            echo "    $file: ok"
        else
            echo "    $file: FAILED"
            grep -m1 -B1 'error:' "$log" | sed 's/^/        /'
            if probe_compile "$log" "$std" "$file" "${STD_INCLUDES[@]}" ${extra[@]+"${extra[@]}"}; then
                echo "        with std includes: ok (only missing #includes)"
            else
                echo "        with std includes: FAILED"
                grep -m1 -B1 'error:' "$log" | sed 's/^/            /'
            fi
        fi
    done
    echo "C++ library features (compiled and linked with -static):"
    local exe
    exe="$(mktemp -u).exe"
    for feature in "${features[@]}"; do
        fname="${feature%%|*}"
        code="${feature#*|}"
        if echo "$code" | "$CXX" "$std" -static -x c++ - -o "$exe" >"$log" 2>&1; then
            echo "    $fname: ok"
        else
            echo "    $fname: not available"
            grep -m2 'error' "$log" | sed 's/^/        /'
        fi
    done
    rm -f "$log" "$exe"
}

zen_compile() {
    local prefix="${1:?usage: windows-report.sh zen-compile <deps prefix>}" std file log
    std="$(std_flag)"
    local flags=("$std" -ferror-limit=0) flag
    for flag in "${BASE_FLAGS[@]}"; do [ "$flag" = -Wfatal-errors ] || flags+=("$flag"); done
    # the libraries' own flags (CURL_STATICLIB for the static libcurl), as the makefiles will take them from pkg-config
    local pcFlags
    read -r -a pcFlags <<<"$(PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig" pkg-config --cflags libcurl libssh2 libidn2 openssl zlib 2>/dev/null)"
    flags+=(${pcFlags[@]+"${pcFlags[@]}"} -I"$prefix/include") # empty arrays: see build-wxwidgets.sh
    echo "zen on Windows x64: $("$CXX" --version | sed -n 1p), $std, libraries from $prefix"
    local ok=0 failed=() extra workDir fileFlags preinclude=""
    workDir="$(mktemp -d)"
    # zen/i18n.h first, on its own and exactly as the makefiles force-include it into every file. While it doesn't compile
    # (it calls std::abs(int64_t) without <cstdlib>), every other file would stop at the same line, so they get <cstdlib>
    # pre-included until it does; once it compiles, nothing is pre-included and every file is checked as the makefiles build it.
    # Headers that no zen/*.cpp includes (socket.h: afs/sftp.cpp, afs/gdrive.cpp) are checked on their own too.
    for file in zen/i18n.h "$ROOT"/zen/*.cpp "$ROOT"/zen/socket.h; do
        if [ "$file" != zen/i18n.h ]; then
            [ -f "$file" ] || continue
            file="zen/$(basename "$file")"
        fi
        # crash_report_sentry.cpp is built only with FFS_SENTRY=1; the macOS implementations (*_mac.*) are not built for Windows
        [ "$file" = zen/crash_report_sentry.cpp ] && continue
        [[ "$file" == *_mac.* ]] && continue
        log="$workDir/$(basename "$file").log"
        fileFlags=("${flags[@]}")
        if [ "$file" = zen/i18n.h ]; then
            extra=(-x c++ /dev/null) # BASE_FLAGS force-include it
        else
            [ -z "$preinclude" ] || fileFlags=("$std" -include cstdlib "${flags[@]:1}") # before the forced zen/i18n.h
            if [[ "$file" == *.h ]]; then extra=(-x c++ -include "$file" /dev/null); else extra=("$file"); fi
        fi
        if (cd "$ROOT" && "$CXX" "${fileFlags[@]}" "${extra[@]}") >"$log" 2>&1 && ! grep -q 'error:' "$log"; then
            ok=$((ok + 1))
            if grep -q 'warning:' "$log"; then echo "== $file: warnings"; cat "$log"; fi
            rm -f "$log"
        else
            failed+=("$file")
            echo "== $file: FAILED ($(grep -c 'error:' "$log") errors)"
            cat "$log"
            if [ "$file" = zen/i18n.h ]; then
                preinclude=1
                echo "== zen/i18n.h does not compile on its own: the other files get <cstdlib> pre-included before it, so that they"
                echo "   show their own errors; a missing <cstdlib> elsewhere shows only once zen/i18n.h compiles"
            fi
        fi
    done
    echo
    echo "== $ok compile, ${#failed[@]} fail${failed[*]:+: ${failed[*]}}"
    if [ ${#failed[@]} -gt 0 ]; then
        echo
        # per file: the first error located in the file itself (the one to fix there), and the first error from an included
        # header that not every failed file reports (one that all of them repeat, such as build_info.h's, says nothing about
        # the file; it is in the list of distinct errors below)
        echo "== Work list: first error per file (in the file itself; [header] first error from an included header that not every failed file shares)"
        # zen/i18n.h, checked on its own, is left out of the count: the other files are checked with it pre-included
        local errors own shared line others=0
        local -A headerErrorFiles=()
        for file in "${failed[@]}"; do
            [ "$file" = zen/i18n.h ] && continue
            others=$((others + 1))
            errors="$(grep 'error:' "$workDir/$(basename "$file").log" | sed -E 's|^'"$ROOT"'/||; s|^\./||')"
            while IFS= read -r line; do
                [ -n "$line" ] && headerErrorFiles["$line"]=$(( ${headerErrorFiles["$line"]:-0} + 1 ))
            done < <(awk -v f="$file:" 'index($0, f) != 1' <<<"$errors" | sort -u)
        done
        for file in "${failed[@]}"; do
            errors="$(grep 'error:' "$workDir/$(basename "$file").log" | sed -E 's|^'"$ROOT"'/||; s|^\./||')"
            own="$(awk -v f="$file:" 'index($0, f) == 1 { print; exit }' <<<"$errors")"
            shared=""
            while IFS= read -r line; do
                if [ -n "$line" ] && [ "${headerErrorFiles["$line"]:-0}" -lt "$others" ]; then shared="$line"; break; fi
            done < <(awk -v f="$file:" 'index($0, f) != 1' <<<"$errors")
            echo "  $file: ${own:-(none in the file itself)}"
            [ -z "$shared" ] || echo "      [header] $shared"
        done
        echo
        echo "== Work list: missing headers (header: files whose compile stops there)"
        for file in "${failed[@]}"; do
            sed -nE "s|.*fatal error: '([^']+)' file not found.*|\1\t$file|p" "$workDir/$(basename "$file").log"
        done | sort -u | awk -F'\t' '{ files[$1] = files[$1] " " $2 } END { for (h in files) print "  <" h ">:" files[h] }' | sort
        echo
        echo "== Work list: distinct errors (count, location: message; files whose compile reports it)"
        for file in "${failed[@]}"; do
            grep -E 'error:' "$workDir/$(basename "$file").log" | grep -v "file not found" |
                sed -E 's|^'"$ROOT"'/||; s|^\./||; s|^([^:]+:[0-9]+):[0-9]+: |\1: |' | sed "s|\$|\t$file|"
        done | sort | uniq | awk -F'\t' '{ n[$1]++; files[$1] = files[$1] " " $2 } END { for (e in n) printf "%5d  %s;%s\n", n[e], e, files[e] }' | sort -k2
    fi
    rm -rf "$workDir"
    [ ${#failed[@]} -eq 0 ]
}

# check_imports <exe>
check_imports() {
    local out="$1"
    # all DLLs it imports must be part of Windows (static C++ library, no libc++.dll or libwinpthread-1.dll); objdump's output
    # is captured first: "objdump | grep -q" could end objdump with SIGPIPE at the first match, which pipefail turns into "no match"
    local headers imports dll
    headers="$("$HOST-objdump" -p "$out")" || return 1
    imports="$(sed -n 's/^[[:space:]]*DLL Name: //p' <<<"$headers")"
    [ -n "$imports" ] || { echo "error: no imported DLLs found in $out (objdump output not understood)" >&2; return 1; }
    echo "imports:"
    while IFS= read -r dll; do echo "    $dll"; done <<<"$imports"
    # an allow-list: the UCRT's api-ms-win-* sets and DLLs that are part of every Windows; anything else (libc++, libwinpthread,
    # libssp, libintl, libiconv, a library of the prefix) should have been linked statically
    local foreign
    foreign="$(grep -viE '^(api-ms-win-[a-z0-9-]+|kernel32|user32|gdi32|shell32|advapi32|ws2_32|crypt32|bcrypt|ncrypt|ole32|oleaut32|comctl32|comdlg32|uxtheme|oleacc|shlwapi|version|winspool|winspool\.drv|imm32|rpcrt4|winmm|msimg32|iphlpapi|secur32|ntdll|dwmapi|userenv|wininet|winhttp|normaliz|dnsapi|mpr|netapi32|setupapi|cfgmgr32|gdiplus|shcore|propsys|wtsapi32|powrprof|dbghelp)\.(dll|drv)$' <<<"$imports")"
    if [ -n "$foreign" ]; then
        echo "error: $out imports DLLs that are not part of Windows (they should have been linked statically):" >&2
        while IFS= read -r dll; do echo "    $dll"; done <<<"$foreign" >&2
        return 1
    fi
}

# check_pdb <exe> <pdb>: the executable names this PDB, by its file name only, and both have the same ID (what Sentry finds it by)
check_pdb() {
    local exe="$1" pdb="$2" debugDir summary exeId pdbId name
    debugDir="$(llvm-readobj --coff-debug-directory "$exe")" || return 1
    summary="$(llvm-pdbutil dump --summary "$pdb")" || return 1
    exeId="$(sed -nE 's/^ *PDBGUID: \{([0-9A-Fa-f-]+)\}.*/\1/p' <<<"$debugDir")"
    pdbId="$(sed -nE 's/^ *GUID: \{([0-9A-Fa-f-]+)\}.*/\1/p' <<<"$summary")"
    name="$(sed -nE 's/^ *PDBFileName: (.*)$/\1/p' <<<"$debugDir")"
    echo "$(basename "$exe"): PDB \"$name\", ID ${exeId:-none}; $(basename "$pdb"): ID ${pdbId:-none}, $(wc -c <"$pdb" | tr -d ' ') bytes"
    [ -n "$exeId" ] && [ "${exeId^^}" = "${pdbId^^}" ] || { echo "error: the IDs of $exe and $pdb differ" >&2; return 1; }
    [ "$name" = "$(basename "$pdb")" ] || { echo "error: $exe names its PDB \"$name\" instead of $(basename "$pdb")" >&2; return 1; }
}

check_exe() {
    local prefix="${1:?usage: windows-report.sh check-exe <deps prefix> <output.exe>}" out="${2:?usage: windows-report.sh check-exe <deps prefix> <output.exe>}"
    local std cflags libs wxFlags wxLibs
    std="$(std_flag)"
    export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
    cflags="$(pkg-config --cflags libcurl libssh2 libidn2 openssl zlib)" || return 1
    libs="$(pkg-config --static --libs libcurl libssh2 libidn2 openssl zlib)" || return 1
    wxFlags="$("$prefix/bin/wx-config" --cxxflags base,core)" || return 1
    # a console program: without wx-config's GUI subsystem flags, so that its output reaches the console and pipes
    wxLibs="$("$prefix/bin/wx-config" --libs base,core | sed -E 's/(^| )-mwindows( |$)/ /g; s/-Wl,--subsystem,windows//g')" || return 1
    echo "cflags: $cflags $wxFlags"
    echo "libs: $libs $wxLibs"
    # shellcheck disable=SC2086 # the flags are word lists
    "$CXX" "${WIN_TARGET_FLAGS[@]}" "$std" -O2 -Wall -static $cflags $wxFlags "$ROOT/.github/build/windows-check.cpp" -o "$out" $wxLibs $libs || return 1
    "$HOST-strip" "$out"
    ls -l "$out"
    check_imports "$out"
}

net_check_exe() {
    local prefix="${1:?usage: windows-report.sh net-check-exe <deps prefix> <output.exe>}" out="${2:?usage: windows-report.sh net-check-exe <deps prefix> <output.exe>}"
    local std cflags libs name sources=()
    std="$(std_flag)"
    export PKG_CONFIG_LIBDIR="$prefix/lib/pkgconfig"
    cflags="$(pkg-config --cflags libcurl libssh2 libidn2 openssl zlib)" || return 1
    libs="$(pkg-config --static --libs libcurl libssh2 libidn2 openssl zlib)" || return 1
    for name in http open_ssl argon2 thread zstring sys_error sys_info sys_info_win sys_version file_access file_io file_io_win file_path \
                file_traverser file_traverser_win resolve_path resolve_path_win process_exec process_exec_win format_unit legacy_compiler; do
        sources+=("$ROOT/zen/$name.cpp")
    done
    # -DNDEBUG like the makefiles' release builds: zen/stream_buffer.h doesn't compile with assert() (isLocked() is missing upstream)
    # shellcheck disable=SC2086 # the flags are word lists
    "$CXX" "${WIN_TARGET_FLAGS[@]}" "$std" -O1 -DNDEBUG -Wall -Wshadow -Wno-unused-function -static -I"$ROOT" -include zen/i18n.h -DWXINTL_NO_GETTEXT_MACRO $cflags \
        "$ROOT/.github/build/windows-net-check.cpp" "$ROOT/libcurl/curl_wrap.cpp" "${sources[@]}" -o "$out" $libs -lole32 -luuid -lshell32 -lbcrypt || return 1
    "$HOST-strip" "$out"
    ls -l "$out"
    check_imports "$out"
}

start_check_exe() {
    local prefix="${1:?usage: windows-report.sh start-check-exe <deps prefix> <output.exe>}" out="${2:?usage: windows-report.sh start-check-exe <deps prefix> <output.exe>}"
    "$CXX" "${WIN_TARGET_FLAGS[@]}" "$(std_flag)" -O1 -Wall -static -municode -I"$prefix/include" "$ROOT/.github/build/windows-start-check.cpp" -o "$out" \
        -L"$prefix/lib" -lz -lgdi32 -luser32 || return 1
    "$HOST-strip" "$out"
    check_imports "$out"
}

case "${1:-}" in
    start-check-exe) shift; start_check_exe "$@"; exit ;;
    check-pdb)       shift; check_pdb "${1:?usage: windows-report.sh check-pdb <exe> <pdb>}" "${2:?usage: windows-report.sh check-pdb <exe> <pdb>}"; exit ;;
    check-imports)   shift; check_imports "${1:?usage: windows-report.sh check-imports <exe>}"; exit ;;
    toolchain)   toolchain_report; exit 0 ;;
    zen-compile) shift; zen_compile "$@"; exit ;;
    check-exe)   shift; check_exe "$@"; exit ;;
    net-check-exe) shift; net_check_exe "$@"; exit ;;
    *)           echo "usage: windows-report.sh toolchain | zen-compile <deps prefix> | check-exe <deps prefix> <output.exe> | net-check-exe <deps prefix> <output.exe> | start-check-exe <deps prefix> <output.exe> | check-imports <exe> | check-pdb <exe> <pdb>" >&2; exit 2 ;;
esac
