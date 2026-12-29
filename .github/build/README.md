# Building the patched libraries

FreeFileSync 14.14 doesn't build against the libraries most Linux distributions ship; the Building section of [CONTRIBUTING.md](../../CONTRIBUTING.md#building) explains why and how to build them by hand.

The scripts here download OpenSSL, libssh2, libcurl and wxWidgets, apply the `Bugs.txt` fixes from [patches/](patches/) and install them into `.build/deps` in the repository, without touching the system. Then they build FreeFileSync and RealTimeSync with the upstream makefiles against them.

## Usage

Install a C++26 compiler (g++ 14 or newer; clang 20 or newer also works, see [Building with clang and libc++](../../CONTRIBUTING.md#building-with-clang-and-libc)) and the system packages they still use. On Debian or Ubuntu:

```bash
sudo apt-get install build-essential g++-14 cmake pkg-config perl patch curl xz-utils bzip2 libgtk-3-dev libxtst-dev libidn2-dev zlib1g-dev
```

Build the libraries (OpenSSL, libssh2, libcurl, wxWidgets; under 10 minutes on 4 cores):

```bash
CC=gcc-14 CXX=g++-14 .github/build/build.sh
```

Build FreeFileSync and RealTimeSync into `FreeFileSync/Build/Bin`:

```bash
CXX=g++-14 .github/build/build-free-file-sync.sh
```

Its object files go to `.build/obj`, not the makefiles' `FreeFileSync/Build/Obj`, so they never mix with objects from the Docker or manual builds, and the binaries are relinked on every run. With `BUILD=debug` in the environment it builds the makefiles' debug FreeFileSync into `FreeFileSync/Build/Debug/Bin` (RealTimeSync has no debug mode).

Each library has its own script (`build-openssl.sh`, `build-libssh2.sh`, `build-curl.sh`, `build-wxwidgets.sh`), so one can be rebuilt alone. `build.sh` skips a library whose version and patch are already installed.

| Variable | Default | Meaning |
| --- | --- | --- |
| `OPENSSL_VERSION`, `CURL_VERSION`, `WXWIDGETS_VERSION` | 3.5.9, 8.21.0, 3.4.0 | Library versions; also accepted as the first argument of each script |
| `LIBSSH2_COMMIT` | `83284a05…` | libssh2 commit to build; FreeFileSync needs the unreleased 1.11.2_DEV API, so this is a pinned master snapshot from just before the 14.13 release |
| `FFS_TARGET` | `linux` on Linux, `macos-<host arch>` on macOS | What the libraries are built for: `linux`, `macos-arm64` or `macos-x86_64` (see [macOS](#macos)), or `win-x86_64` on an x86_64 Linux host (see [Windows](#windows)) |
| `LIBIDN2_VERSION` | 2.3.8 | macOS and Windows only: libidn2 version |
| `ZLIB_VERSION` | 1.3.2 | Windows only: zlib version |
| `FFS_LLVM_MINGW` | unset | Windows only: an unpacked llvm-mingw to use instead of the pinned release `fetch-llvm-mingw.sh` puts into `$FFS_BUILD_DIR/toolchains` |
| `FFS_BUILD_DIR` | `<repo>/.build` | Downloads, unpacked sources and build trees |
| `FFS_DEPS_PREFIX` | `$FFS_BUILD_DIR/deps` (Linux), `$FFS_BUILD_DIR/deps/<target>` (macOS, Windows) | Install prefix of the libraries |
| `FFS_SKIP_PATCHES` | unset | Set to `1` to build a version that has no patch in `patches/`. An unpatched wxWidgets still compiles: the makefiles detect the missing `wxColorHook`, warn, and build without the dark mode contrast fix |
| `FFS_UNPATCHED` | unset | Set to `1` to build every library without its patch, even when `patches/` has one. CI uses it to check that FreeFileSync still compiles against stock libraries |
| `FFS_SYSTEM_LIBS` | unset | `build-free-file-sync.sh` only: space-separated pkg-config names (`openssl`, `libssh2`, `libcurl`) that may come from the system instead of the prefix, e.g. `"openssl libcurl"` to build against the distribution's packages. The script refuses to build if one of them is also installed in the prefix, since the prefix's copy would be used |
| `JOBS` | `nproc` | Parallel make jobs |

wxWidgets is linked statically. OpenSSL, libssh2 and libcurl are shared libraries found through an rpath to `.build/deps/lib`, so the binaries only run on the machine that built them unless those libraries are copied along.

## macOS

The libraries, `zen/`, the engine library (`libffs_engine.a`, see [CONTRIBUTING.md](../../CONTRIBUTING.md#the-engine-library)) and the two apps ([macOS apps](../../CONTRIBUTING.md#macos-apps)) build on macOS (milestone M3 of [docs/PORTING_PLAN.md](../../docs/PORTING_PLAN.md)), packed into one `.dmg` per architecture by `wrap-mac-dmg.sh`, also with crash reporting (`FFS_SENTRY=1`); the libraries with the same scripts and `FFS_TARGET=macos-arm64` or `macos-x86_64`:

```bash
brew install bash coreutils flock pkgconf make   # bash 4+, sha256sum, realpath -m, nproc, flock; GNU make 4 as gmake
FFS_TARGET=macos-arm64  .github/build/build.sh
FFS_TARGET=macos-x86_64 .github/build/build.sh   # cross-compiled with -arch x86_64 on an Apple silicon Mac
gmake -C FreeFileSync/Source engine              # the engine against .build/deps/macos-<host arch>; ARCH=x86_64 for the other one
gmake -C FreeFileSync/Source && gmake -C FreeFileSync/Source/RealTimeSync   # the apps: Build/Bin/macos-<arch>/*.app
```

Each target is installed into `.build/deps/<target>`, as static libraries only, for one architecture and the deployment target `FFS_MACOS_DEPLOYMENT_TARGET` in `common.sh`, which every library is checked against (`lipo -archs`, `otool -l`). The compiler is Xcode's clang (`CC=clang CXX=clang++`, override through the environment; CI selects the newest Xcode 26.x on the runner image with `DEVELOPER_DIR`, the toolchain the apps will be built with); pkg-config sees only the prefix, so nothing from Homebrew ends up in a library. What differs from Linux:

- **OpenSSL**: `no-shared` with the `darwin64-arm64-cc`/`darwin64-x86_64-cc` target.
- **libssh2**: static, against that OpenSSL and the SDK's zlib, with the `Bugs.txt` patch.
- **libidn2** (`build-libidn2.sh`, macOS only): static, with libidn2's bundled copy of the libunistring parts it needs and without gettext. FreeFileSync calls libidn2 itself (`zen/socket.h`), not only through libcurl, so the port keeps the same IDN implementation as Linux; curl's `--with-apple-idn` would cover curl only. The archive's checksum in `common.sh` is the one Homebrew's libidn2 formula pins.
- **libcurl**: static, with the `Bugs.txt` patch, OpenSSL plus `--with-apple-sectrust` (certificates are verified with the macOS trust store, so no CA bundle has to ship), libssh2, libidn2 and the SDK's zlib; every other optional dependency is switched off explicitly.
- **wxWidgets**: wxOSX/Cocoa with the same feature set as on Linux, `--disable-exceptions --disable-catch_segvs`, wx's bundled image libraries (`--disable-sys-libs`) and the SDK's zlib. Of the `Bugs.txt` fixes in the patch, `wx/settings.h` (the color hook), `src/aui` and `src/common` take effect on macOS; the `src/gtk` and `src/unix` hunks apply but aren't compiled there.

`macos-report.sh toolchain` is an informational report (compiler and libc++ versions of Xcode's clang and Homebrew LLVM, which `-std=` they accept, a syntax check of zen code without platform-specific includes, and the oldest deployment target per C++ library feature). `macos-report.sh zen-compile <arch> <prefix>` syntax-checks every `zen/*.cpp` and `zen/*.mm` (and `zen/socket.h`, which only the AFS code includes) for macOS against the libraries in the prefix, with the makefiles' warning flags, printing every error and failing if a file doesn't compile; `crash_report_sentry.cpp` is left out (it needs sentry-native; the workflow compiles it, and builds and tests the apps with it, separately).

Toolchain findings from GitHub's `macos-15` runner, made when the macOS jobs ran there: Xcode 16.4 (Apple clang 17.0.0, libc++ 19) and Xcode 26.3 (Apple clang 17.0.0, libc++ 20) both accept `-std=c++26`, as does Homebrew LLVM 23. Apple's libc++ makes floating-point `std::to_chars` and `std::format` available from macOS 13.3 on, hence the deployment target 13.3 (zen uses `to_chars(double)`); floating-point `std::from_chars` is deleted in libc++ 19 and needs macOS 26 in libc++ 20 (also with Homebrew LLVM against the system libc++), so `zen/legacy_compiler.cpp` falls back to `strtod_l` in the C locale when libc++'s availability macro `_LIBCPP_AVAILABILITY_HAS_FROM_CHARS_FLOATING_POINT` is 0 (with the same results as libstdc++ and libc++ for every input the tests try); `std::jthread` exists from libc++ 20 on. Apple clang needs no `-Wno-*` flag beyond the makefiles' clang set for `zen/`.

The macOS jobs run on the owner's self-hosted Mac for pushes, manual runs and pull requests from this repository, and on GitHub's `macos-15` for pull requests from forks or with `MACOS_RUNNER=hosted` (see [CONTRIBUTING.md](../../CONTRIBUTING.md#self-hosted-macos-runner)). The [macOS build workflow](../workflows/macos-build.yml) runs both and caches each target's prefix under a key of compiler, SDK, scripts and patches. Then it compiles all of `zen/` against each target's prefix (`zen-compile`, uploaded as `zen-compile-<arch>.txt`), builds `libffs_engine.a` with the makefile (`gmake engine ARCH=<arch>`, log uploaded as `engine-<arch>.txt`), compiles `zen/crash_report_sentry.cpp` through the makefile's `FFS_SENTRY=1` rules against the cached sentry-native, runs `Tests/zen/run.sh` for the architecture (x86_64 under Rosetta 2), and builds, checks, zips and starts both apps and runs a batch job (see [macOS apps](../../CONTRIBUTING.md#macos-apps)); builds both apps again with `FFS_SENTRY=1` against a fake DSN and runs `Tests/sentry/run.sh` on them; artifacts per architecture: `FreeFileSync-<version>-macos-<arch>.zip`, `screenshots-macos-<arch>` and the logs. The `DMG` job turns the zips into `FreeFileSync-<version>-macos-<arch>.dmg` (`wrap-mac-dmg.sh`). `resources/` holds files the source zip lacks (`Animal.dat`, see its README). The `sync tests` and `ZIP AFS test` workflows restore the same library cache (same key) for their macOS entries. It uploads per architecture `macos-libraries-<arch>.tar.gz` (build log and a manifest with versions, architectures and deployment targets).

## Windows

The libraries for Windows x64 (milestone M4 of [docs/PORTING_PLAN.md](../../docs/PORTING_PLAN.md); the engine library, its tests and both apps build against them, and `package-windows.sh` packs the apps) are cross-compiled on an x86_64 Linux host with the same scripts:

```bash
sudo apt-get install make cmake pkg-config perl patch curl xz-utils bzip2
FFS_TARGET=win-x86_64 .github/build/build.sh
```

`build.sh` first runs `fetch-llvm-mingw.sh`, which downloads llvm-mingw `FFS_LLVM_MINGW_VERSION` (20261117: LLVM 23.1.6, clang with lld, libc++ and mingw-w64 headers and import libraries for the UCRT; the `ucrt-ubuntu-22.04-x86_64` build, which runs on glibc 2.35 and later) from its GitHub release, checks it against the SHA-256 in `common.sh` (the digest GitHub shows for the asset) and unpacks it to `.build/toolchains`. `common.sh` then puts its `bin/` first on `PATH` and uses its `x86_64-w64-mingw32-` tools (`clang`, `clang++`, `ar`, `ranlib`, `windres`, ...) whatever `CC` and `CXX` say, so a compiler meant for the Linux build can't leak in. Everything is installed into `.build/deps/win-x86_64` as static libraries; `verify_target_arch` checks each one holds x86-64 COFF objects only (no host object, no DLL import member). What differs from macOS:

- **zlib** (`build-zlib.sh`, Windows only): Windows has none, so one static zlib (1.3.2) serves `zen/zlib_wrap.cpp`, libssh2, libcurl and wxWidgets (`--with-zlib=sys` finds it in the prefix); upstream's note in `zlib_wrap.cpp` wants the zlib that wxWidgets links.
- **OpenSSL**: `no-shared` and `no-module` (the legacy provider is part of `libcrypto.a`, no `legacy.dll`) with the `mingw64` target. Its built-in directories are `C:/Program Files/Common Files/SSL` (OPENSSLDIR, where libssl looks for `openssl.cnf` by itself) and `C:/Program Files/OpenSSL/lib/{engines-3,ossl-modules}`, set at `make` time: folders only administrators can write to, never a path of the build machine (a Linux path like `/home/runner/...` would name `\home\runner\...` on the current drive, which any user can create). As on macOS, the flags OpenSSL keeps as text get neither the path map nor the prefix's `-I`.
- **libssh2**: static, against that OpenSSL and the prefix's zlib, through CMake with `CMAKE_SYSTEM_NAME=Windows` and find-root paths limited to the prefix and the toolchain's sysroot.
- **libidn2**: as on macOS (static, bundled libunistring parts, no gettext); curl's `--with-winidn` is not used, since FreeFileSync calls libidn2 itself.
- **libcurl**: static, OpenSSL, libssh2, libidn2 and zlib as on macOS; Schannel, WinIDN and LDAP off. `--enable-windows-unicode`: host names and paths are UTF-8, as zen passes them (without it, international host names fail). Certificates are verified against the Windows certificate store: `--enable-ca-native` makes `CURLSSLOPT_NATIVE_CA` the default, the counterpart of `--with-apple-sectrust` on macOS, so roots an administrator or company deployed are trusted as by other Windows programs. curl copies the ROOT store's certificates into OpenSSL as they are at that moment; that does not trigger Windows' on-demand download of missing roots (only CryptoAPI's own chain building does), so a root Windows hasn't fetched yet is unknown to it. `Resources/cacert.pem`, which the app passes as `CURLOPT_CAINFO` (`libcurl/curl_wrap.cpp`, for Google Drive) and which is searched in addition to the store, covers that gap, so the Windows package has to keep shipping it. No CA bundle or path of the build machine is compiled in (`--without-ca-bundle --without-ca-path --without-ca-fallback`).
- **wxWidgets**: wxMSW with the same feature set, `--disable-exceptions --disable-catch_segvs`, wx's bundled image libraries (`--disable-sys-libs`) and the prefix's zlib. Of the `Bugs.txt` fixes, `wx/settings.h`, `src/aui` and `src/common` take effect; the `src/gtk` and `src/unix` hunks apply but aren't compiled.

`FFS_SENTRY=1` also builds sentry-native for Windows, see [below](#sentry-native-crash-reporting).

`windows-report.sh` has four parts: `toolchain` (informational: clang, libc++ and mingw-w64 versions, the default `_WIN32_WINNT`, the C runtime, which `-std=` the compiler accepts, which C++ library features compile and link, and the portable zen headers), `zen-compile <prefix>` (every `zen/*.cpp` and `zen/socket.h` syntax-checked for Windows against the prefix with the makefiles' clang warnings, all errors, then a work list: first error per file, missing headers and distinct errors with the files they occur in; fails while any file fails), `check-exe <prefix> <exe>`, which builds `windows-check.cpp` with `-static` against all libraries (wxBase and wxCore included) and checks that it imports no DLL that should have been linked in. The program checks at run time the Windows version (and Wine's), libc++ (`to_chars`/`from_chars` of doubles, `std::format`, `std::jthread`, non-ASCII file names through `std::filesystem` and `fstream`), each library, OpenSSL's built-in directories and libcurl's features, and with `--https <url>` and `--https-bad <url>` that one server's certificate verifies against the Windows store and another's is refused. `net-check-exe <prefix> <exe>` builds `windows-net-check.cpp` with `libcurl/curl_wrap.cpp` and the `zen/` files it needs: sockets, HTTP requests and their errors against a server inside the program, RSA key and signature functions, and with `--https <url> <CA file>` and `--https-bad <url> <CA file>` HTTPS with a CA file. `run-windows-check.sh <check exe> <net check exe> [runner]` runs both, with github.com and a local `openssl s_server` with a self-signed certificate, e.g. `run-windows-check.sh ./windows-check.exe ./windows-net-check.exe wine`.

The [Windows build workflow](../workflows/windows-build.yml) runs on `ubuntu-24.04`: the `Libraries` job fetches the toolchain, restores or builds the prefix (cached under the toolchain release and the hash of the scripts and patches), checks every library (x86-64 COFF only, no DLL or import library, no path of the build machine), uploads `windows-libraries-x86_64` (build log and manifest), the toolchain report and the zen probe's log `zen-compile-win-x86_64.txt` (it must compile every file; its result also goes into the job summary), builds the engine library and both apps (`make TARGET_OS=win`), builds the check programs, and packs the apps with `package-windows.sh` (artifact `FreeFileSync-<version>-windows-x86_64.zip`; it fails if a program needs a DLL that is not part of Windows, contains a path of the checkout, or if a resource is missing). The `Apps (Wine)` and `Apps (Windows)` jobs run `check-windows-apps.sh` on the unpacked package: `windows-start-check.exe` (built by `windows-report.sh start-check-exe`) starts each app, waits for its main window, fails on an error popup, saves screenshots (artifacts `windows-apps-screenshots-wine` and `windows-apps-screenshots-windows`) and closes the window; then FreeFileSync mirrors a folder in batch mode. `windows-report.sh check-imports <exe>` fails if a program needs a DLL that is not part of Windows, `check-pdb <exe> <pdb>` if a debug file does not belong to the executable. The `Sentry build` job builds sentry-native and both apps with `FFS_SENTRY=1` and a fake DSN, and checks their debug files with `sentry-cli`; the `Apps` jobs check that package as well and run `Tests/sentry/run-windows.sh` on it. The `Wine` job runs the check programs under Ubuntu's Wine, the `Windows` job on `windows-2025`.

## sentry-native (crash reporting)

`build-sentry-native.sh` builds sentry-native (default 0.17.6, `SENTRY_NATIVE_VERSION`; the release asset `sentry-native.zip`, which includes the Crashpad sources, checksum in `common.sh`) for builds with `FFS_SENTRY=1` (see [CONTRIBUTING.md](../../CONTRIBUTING.md#crash-reporting)); `build.sh` runs it only when `FFS_SENTRY=1` is set. It installs static libraries, `bin/crashpad_handler` and a `lib/pkgconfig/sentry-native.pc` for the makefiles into its own prefix, `FFS_SENTRY_PREFIX` (default `.build/sentry`, `.build/sentry/<target>` on macOS and for Windows), with its own stamps, so CI caches it apart from the other libraries. Backend Crashpad, transport curl: on Linux against the libcurl pkg-config finds (the prefix's after `build.sh`, the distribution's with `FFS_SYSTEM_LIBS`), which `crashpad_handler` also loads at run time with `dlopen("libcurl.so.4")`; on macOS against the prefix's static `libcurl.a` (`crashpad_handler` uploads with the system's NSURLSession there); for Windows cross-compiled with llvm-mingw against the prefix's static `libcurl.a` and `libz.a` (`crashpad_handler.exe` uploads with WinHTTP), with Crashpad's MASM sources assembled by the toolchain's `llvm-ml`, with sentry-native's screenshots switched off, without the environment block, the command line and other strings of the process in Crashpad's dumps (a patch in the script), and with a small program linked at the end to check that `sentry-native.pc` names all libraries. It uses `CC`/`CXX`, and `STDLIB=libc++` adds `-stdlib=libc++`; on macOS it builds for the target architecture and deployment target and is checked like the other libraries. `fetch-sentry-cli.sh` downloads a pinned, checksummed `sentry-cli` for the CI symbol upload (Linux per architecture, macOS the universal binary).

## Packaging

`package.sh` turns the build into a portable `FreeFileSync_<version>_Linux_<arch>.tar.gz` and a `freefilesync_<version>_<arch>.deb` in `.build/dist` (it needs `patchelf`, `dpkg-dev` and `unzip`):

```bash
.github/build/package.sh
```

It copies the libraries the binaries load from `.build/deps` next to them in `Bin/`, sets an `$ORIGIN` rpath on the binaries and those libraries, and checks that nothing is still loaded from `.build/deps`. The `.deb` installs to `/opt/FreeFileSync` with `freefilesync` and `realtimesync` launchers and desktop entries; its other dependencies come from `dpkg-shlibdeps`, so it installs on the distribution release it was built on and newer ones. `DEB_VERSION_SUFFIX` is appended to the `.deb` version. With `FFS_SENTRY=1` (a build with crash reporting) it also ships `crashpad_handler` and moves the binaries' debug info into `.build/debug-files` (`<exe>.debug` and the shipped `<exe>`, with matching build IDs) for the upload to Sentry; the shipped binaries keep their symbol table as before. The `.deb` names the GitHub repository of the `origin` remote as its homepage; set `GITHUB_REPOSITORY=<owner>/<name>` to name another.

## Updating for a new release

When an upstream release changes the library versions in `Bugs.txt`, update the defaults in the scripts and the checksums in `common.sh`, and port the `Bugs.txt` fixes to the new sources as `patches/<name>-<version>.patch` (a unified diff applied with `patch -p1` in the unpacked source tree). The scripts refuse to build a version without a patch, so a forgotten patch shows up as an error rather than a subtly broken build.

## CI

The [Linux build workflow](../workflows/linux-build.yml) runs these scripts in four jobs:

- **Packages**: x86_64 and aarch64 on native Ubuntu 24.04 runners with g++ 14, against all the patched libraries, then `package.sh`. The `.deb` and tar.gz of each architecture are uploaded as workflow artifacts for 30 days.
- **Stock libraries**: an Ubuntu 26.04 container that builds libssh2 and wxWidgets with `FFS_UNPATCHED=1` and takes OpenSSL and libcurl from the distribution (`FFS_SYSTEM_LIBS="openssl libcurl"`). It only compiles, to keep the fallbacks for unpatched libraries working: the `wxColorHook` declaration in `wx+/darkmode.cpp`, the `MAX_SFTP_*` values in `afs/sftp.cpp` and the libcurl version checks in `libcurl/curl_wrap.cpp`.
- **clang + libc++**: Ubuntu 24.04 with clang 20 and `STDLIB=libc++`, against the patched libssh2 and a wxWidgets built with `CXXFLAGS=LDFLAGS=-stdlib=libc++` (cached under a key that includes the compiler and those flags), and the distribution's OpenSSL and libcurl. It links both apps as `<app>_x86_64-clang-libc++`, checks that they use libc++ and runs `check-app-starts.sh` on each: under Xvfb with an empty `HOME`, the main window must appear, no window may be titled like an error or warning, and stderr must not report an error.
- **Sentry build**: g++ 14 against the Packages job's libraries and sentry-native (cached on its own), both apps built with `FFS_SENTRY=1` and a fake DSN, then `Tests/sentry/run.sh` on the build and on its package, and the split debug files checked with `sentry-cli debug-files check`. With the repository secret `SENTRY_DSN` the Packages jobs build with crash reporting too, and upload the debug files when `SENTRY_AUTH_TOKEN`, `SENTRY_ORG` and `SENTRY_PROJECT` are set.

With `CXX` set to clang or `STDLIB` set, `build-free-file-sync.sh` uses the same name suffix as the makefiles (`-clang`, `-libc++`) for the binaries and object folders. Use a separate `FFS_BUILD_DIR` per toolchain anyway: wxWidgets in `.build/deps` is built for one C++ library.

The macOS jobs (`macos-build.yml`, and the macOS entries of `zen-tests.yml`, `sync-tests.yml` and `zip-sync.yml`) run on the owner's self-hosted Mac for trusted events and on `macos-15` for pull requests from forks or with the repository variable `MACOS_RUNNER=hosted` ([CONTRIBUTING.md](../../CONTRIBUTING.md#self-hosted-macos-runner)). Two scripts here serve both: `select-xcode.sh` picks the Xcode by version and by what its clang accepts (newest 26.x, else the newest later one; it fails naming the requirement), and `mac-runner.sh` does the self-hosted part (`setup`: tool and disk checks instead of installs, masking, `TMPDIR` in `$RUNNER_TEMP`, `-ffile-prefix-map`; `cache`: a local library cache next to the checkout instead of `actions/cache`; `scrub`: private paths and names out of uploaded logs; `cleanup`: processes, disk images, trash items, crash reports, Launch Services entries and app preferences of the job, build output; `self-test`: the cleanup's path checks against hostile inputs). On GitHub's runners those only report. `mac-runner.sh check-binaries` runs on every runner and fails when a built executable or dSYM contains a path in the build machine's home folder: on macOS `common.sh` maps source paths with `-ffile-prefix-map` (`PATH_MAP_FLAG`) and `build-openssl.sh` keeps OpenSSL's default built-in directories (`/usr/local/ssl`, `/usr/local/lib/{engines-3,ossl-modules}`) and leaves the path map and `CPPFLAGS` out, because OpenSSL stores its compiler flags in libcrypto.

These scripts are the only place the CI pins library versions. The root `Dockerfile` has its own copy of the libssh2 commit and the libcurl and wxWidgets versions, so update it as well when a new release changes them.
