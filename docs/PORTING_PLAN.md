# Multi-platform port: plan and architecture

Goal: make this fork build and run on macOS and Windows as well as Linux, add crash reporting, and then replace the wxWidgets UI with a Slint UI. The upstream source zips are Linux-only (no `_WIN32`/`__APPLE__` code anywhere), so the platform layer has to be written here.

Status and decisions are tracked in [`PROGRESS.md`](../PROGRESS.md). This file is the design; update it when the design changes.

## Order of work

| # | Milestone | Ends with a PR when |
|---|---|---|
| M1 | Foundation: platform macros, `zen` unit tests, clang/libc++ portability, macOS dependency builds in CI | Linux still builds with g++; the same sources compile with clang + libc++ on Linux; `Tests/zen` passes; macOS CI builds the third-party libraries |
| M2 | Sentry crash reporting (Linux first, platform-neutral design) | A Linux build with `FFS_SENTRY=1` reports a test crash; builds without it contain no Sentry code |
| M3 | macOS port | `FreeFileSync.app` and `RealTimeSync.app` build in CI for arm64 and x86_64, `Tests/zen` and the headless sync test pass on macOS, DMGs are uploaded as artifacts |
| M4 | Windows port | `FreeFileSync.exe` and `RealTimeSync.exe` cross-build from Linux, tests pass under Wine and on a Windows runner, a zip is uploaded |
| M5 | Engine without wxWidgets | `base/`, `afs/`, `zen/` build as a library that does not link wx |
| M6+ | Slint UI (spike, main window, dialogs, platform gaps) | Planned in detail after M5 |

Each milestone is one pull request from `dev` to `main`. The coordinator watches it, fixes what CI and reviews turn up, squash-merges it once all checks pass, and continues with the next milestone. A milestone that grows too large is split at the step boundaries listed below, each split getting its own PR.

## Architecture

### Platform selection

- Three macros, one always defined: `ZEN_LINUX`, `ZEN_MAC`, `ZEN_WIN`. They are set in `zen/build_info.h` from the compiler's predefined macros (`__linux__`, `__APPLE__`, `_WIN32`), so no build flag is needed. These are the names upstream uses in its own (unpublished) platform code.
- No code outside `zen/`, `wx+/` and the few known spots in `FreeFileSync/Source` may test compiler macros directly.

### Where platform code goes

Upstream changes almost every file in every release, so the rule is to keep the diff against upstream small and regular:

- **Small differences** (a flag, a different call): `#if defined ZEN_LINUX / #elif defined ZEN_MAC / #elif defined ZEN_WIN` in place, with the existing Linux code untouched inside its branch.
- **Whole features that differ** (directory watching, recycle bin, icon loading, shutdown): the existing file keeps the Linux implementation, wrapped in one `#ifdef ZEN_LINUX`. New files hold the others: `zen/dir_watcher_mac.cpp`, `zen/recycler_mac.mm`, `zen/dir_watcher_win.cpp`, and so on. The header stays shared.
- **Objective-C++** only in `*_mac.mm` files, behind plain C++ headers. No Cocoa types in headers.
- **POSIX code shared by Linux and macOS** stays in the existing file; only Linux-only calls (`statfs` from `sys/vfs.h`, `copy_file_range`, `fallocate`, `posix_fadvise`, `pipe2`, `accept4`, `SOCK_CLOEXEC`, `MSG_NOSIGNAL`, `/proc`, `prctl`, SELinux, inotify, GIO/GLib) are branched.

### Platform feature map

| Feature | Linux (today) | macOS | Windows |
|---|---|---|---|
| File I/O, attributes, times | POSIX, `utimensat` | POSIX, `fcopyfile`/`clonefile`, `setattrlist` for creation time | Win32 `CreateFileW` with `\\?\` long paths |
| `Zstring` | UTF-8, case-sensitive | UTF-8, NFC/NFD-aware comparison, case-insensitive volumes | UTF-8 inside, UTF-16 at the API boundary |
| Permissions, extra data | mode, owner, SELinux, xattr | mode, owner, xattr, ACLs via `copyfile` | attributes; ACLs and alternate streams later |
| Symlinks | `readlink`/`symlink` | same | `CreateSymbolicLinkW`, junctions |
| Directory watching | inotify | FSEvents | `ReadDirectoryChangesW` |
| Recycle bin | GIO `g_file_trash` | `NSFileManager trashItemAtURL` | `IFileOperation` |
| Error text | `errno`, GLib errors | `errno`, `NSError`/`OSStatus` | `GetLastError`, `HRESULT` |
| System info, paths | `/proc`, XDG dirs, `getpwuid_r` | `sysctl`, `~/Library/Application Support/FreeFileSync`, app bundle `Resources` | registry/`SHGetKnownFolderPath`, `%APPDATA%` |
| Shutdown, sleep, open file | `systemctl`, `xdg-open` | `osascript`/IOKit, `open` | `ExitWindowsEx`, `ShellExecuteW` |
| File icons, thumbnails | GTK icon theme | `NSWorkspace` | `SHGetFileInfoW`/`IShellItemImageFactory` |
| UI toolkit (until Slint) | wxGTK 3 | wxOSX/Cocoa | wxMSW |
| Volume Shadow Copy | n/a | n/a | deferred, noted as missing |

### Build system

- The two Makefiles stay the entry points. They detect the host with `uname -s` and accept `TARGET_OS=linux|mac|win` and `ARCH=` for cross builds. Platform file lists and flags are separate blocks; the Linux block stays as upstream wrote it.
- Compilers: g++ 14+ on Linux (unchanged). macOS uses clang with libc++ (Apple clang if it accepts the code, otherwise Homebrew LLVM with its libc++ bundled into the app). Windows uses llvm-mingw (clang + libc++, UCRT) cross-compiling from Linux.
- GCC-only warning flags move into a GCC block; clang gets an equivalent set.
- Third-party libraries are built by the existing scripts in `.github/build/`, extended with a target parameter. Outputs stay under `.build/deps/<target>`.

### macOS builds in CI

Musikku cross-builds its JVM app for every OS from Linux with Conveyor and only wraps the DMG on a macOS runner. A C++ app cannot follow that fully: cross-compiling for macOS from Linux needs Apple's SDK, which may not be redistributed or downloaded outside Apple hardware. So:

- One macOS arm64 runner builds arm64 natively and cross-compiles x86_64 with `-arch x86_64` (same SDK), dependencies included.
- A second job, modelled on Musikku's `wrap-mac-dmg`, wraps each `.app` into a `.dmg` with `create-dmg` and uploads one artifact per architecture with `archive: false`.
- Apps are ad-hoc signed (`codesign -s -`). Notarization needs an Apple Developer ID and is left for later; the PR text explains how to open an unnotarized build.
- Windows keeps the Musikku shape: cross-built from Linux, tested under Wine, with a Windows runner job that runs the unit tests natively.

### Tests

- `Tests/zen/`: unit tests for the platform layer (create/copy/move/delete, symlinks, times, permissions, traversal, long and Unicode names, `Zstring` comparison, directory watcher events, recycle bin). No framework dependency: one small header with `CHECK` macros, the same style as `Tests/zip_afs`. They run on every platform in CI.
- `Tests/sync/`: a headless driver that links the engine, compares and synchronizes two temporary folder trees in mirror, two-way and update mode, and checks the result. It runs on every platform.
- UI smoke test in CI for packaged apps: start the app, check it stays up for a few seconds and exits cleanly, keep a screenshot as an artifact.

### Sentry

Same shape as Musikku's `crashlytics` / `crashlytics-empty` pair: one interface, a real implementation and an empty one, chosen at build time.

- `zen/crash_report.h`: `initCrashReporting(config)`, `addBreadcrumb()`, `captureError()`, `shutdownCrashReporting()`. `zen/crash_report_sentry.cpp` implements it with sentry-native (Crashpad backend, handler shipped next to the binary); `zen/crash_report_none.cpp` is empty.
- `make FFS_SENTRY=1 SENTRY_DSN=...` selects the real one. The default build, and any build without a DSN, links the empty one and contains no Sentry code. CI passes the DSN from the `SENTRY_DSN` repository secret, as Musikku does through `local.properties`.
- Privacy: only crashes and unexpected internal errors are sent, never sync logs. Paths, URLs, user and host names are scrubbed from report texts (`zen/crash_scrub.*`); minidumps still carry module paths and stack memory, which cannot be removed on the client.
- Consent: nothing is uploaded before the user has answered the first-start notice. Until then reports are kept; the answer (stored as `<CrashReports Enabled=.../>` in `GlobalSettings.xml`, written at once) sends or deletes them. Batch runs without a stored answer send nothing, running apps pick up a changed answer within seconds, and `FFS_NO_CRASH_REPORT=1` always turns reporting off.
- Release name `freefilesync@<ffsVersion>+<short sha>`. CI uploads debug symbols (ELF debug files, dSYM, PDB) with `sentry-cli` using `SENTRY_AUTH_TOKEN`, `SENTRY_ORG` and `SENTRY_PROJECT` (Windows as of M4: the PDBs are made and checked with `sentry-cli debug-files check`; `windows-build.yml` has no upload step and reads no `SENTRY_DSN` yet).

## Steps

Each step is one coding task, followed by review, fixes, a commit and a push.

### M1 Foundation
1. `ZEN_LINUX/ZEN_MAC/ZEN_WIN` in `zen/build_info.h`; `Tests/zen` with a Linux baseline; CI job for it.
2. Clang + libc++ on Linux: Makefile compiler blocks, source fixes, CI compile job. This catches most macOS compiler errors where they can be reproduced locally.
3. `.github/build` scripts take a target; macOS workflow builds and caches OpenSSL, curl, libssh2 and wxWidgets for arm64 and x86_64.

### M2 Sentry
1. Interface, empty implementation, sentry-native build script, Makefile switch, init in both apps.
2. Path scrubbing, opt-out setting, first-start notice, test-crash switch for CI, symbol upload in the Linux workflow.

### M3 macOS
1. `zen` core (file access, I/O, traversal, paths, errors, system info, threads, processes, `Zstring`): `Tests/zen` green on macOS.
2. `zen` features: FSEvents watcher, recycle bin, shutdown, network bits.
3. `afs/native`, `base/` (icons, directory lock), `ffs_paths`: engine builds, `Tests/sync` green on macOS.
4. `wx+/` and `ui/` without GTK calls; app bundles for FreeFileSync and RealTimeSync.
5. DMG job, Sentry on macOS with dSYM upload, UI smoke test.

### M4 Windows
1. Toolchain and dependency cross builds (llvm-mingw, wxMSW).
2. `zen` core with UTF-16 boundary and long paths: tests under Wine and on a Windows runner.
3. `zen` features: watcher, recycle bin, shutdown, sockets.
4. `afs/native`, `base/`, paths, engine and `Tests/sync`. `afs/sftp.cpp` and `afs/gdrive.cpp` on `zen/socket.h` (gdrive's listening socket: `initWinsock()` first, `WSA_FLAG_NO_HANDLE_INHERIT`); link `ws2_32`, `powrprof`, `ole32`, `uuid`, `user32`, `shell32`, `advapi32`; `Tests/sync/main.cpp` writes `LastOnlineVersion`; the Windows makefile blocks get the same dependency tracking as macOS.
5. `wx+/`, `ui/`, resources (icon, manifest, version info), zip package, Sentry with PDB upload. Link both apps (`-municode`/`-mwindows`, `windres` for icon, version and manifest; a `win` block in `RealTimeSync/Makefile`; a Windows `wx+/taskbar`), the launcher `FreeFileSync.exe` beside `Bin\FreeFileSync_x64.exe`, per-monitor DPI (`wx+/dc.h` has never been seen on a screen; decided on 2026-12-25: system DPI awareness for now, see `PROGRESS.md`), "Show in file manager" with a comma or `%` in the name. RealTimeSync and "safely remove" of a watched drive (`CM_Register_Notification` on the folder handle). External commands (`ui/main_dlg.cpp`): refuse a macro inside an open quote of the user's template, handle `escapeCommandArg()`'s error for names containing `"`, and escape the restart path passed to `consoleExecute()`. RealTimeSync (`RealTimeSync/tray_menu.cpp`): `%change_path%` and the other change macros are inserted into the command line raw; on Windows they go through `escapeCommandArg()` first, and `MANUAL.md`'s Windows example is corrected. `replaceMacro` escapes only the macros a template actually uses (today it escapes all eight, so one refused name would block every command). A program path containing `%` is split by `CommandLineToArgvW`, which wxWidgets uses at start-up: the restart path needs its own handling. If the manifest ever sets `activeCodePage` to UTF-8, the best-fit check in `escapeCommandArg()` must use the system's ANSI code page instead of `CP_ACP`. Every caller of `escapeCommandArg()` reports its `SysError` to the user (`ui/main_dlg.cpp`, `RealTimeSync/config.cpp` catch only `FileError` today). The package must ship `Resources/cacert.pem`: libcurl reads the Windows ROOT store as it is (`--enable-ca-native` through OpenSSL does not trigger Windows' on-demand root download), and the file covers roots Windows has not fetched yet.

### M5 Engine library
Goal: `base/`, `afs/` and `zen/` build as a library that neither includes nor links wxWidgets, and `Tests/sync` links against it without wx on Linux, macOS and Windows. Planned on 2026-12-29 against the sources with upstream 14.14 merged (wxWidgets 3.4.0), by reading and `git grep`; nothing was built for the plan, statements about wx 3.4.0's behaviour are unverified, and the line counts are estimates. M5's steps start once 14.14 is in `main` and `dev`, and no upstream release is merged between step 3 and the end of the fan-out.

**Inventory.** `zen/`, `zenXml/`, `libcurl/` and `afs/*` have no wx include (`zen/` names wx only in comments and in the `WXINTL_NO_GETTEXT_MACRO` assert; `base/speed_test.cpp` only in a comment block). On Linux the makefile takes only `--cflags` for GTK, so GTK's link flags come solely from `wx-config --libs`. `make engine` compiles with the app's flags including `wx-config --cxxflags`, and `engine-flags` prints the wx libraries, so `Tests/sync` links wx today (through `config.h`, then `localization.o`, and through `afs/native.o`, which pulls in the icon loader).

| File | wx use | Where | Replacement | Upstream lines, risk |
|---|---|---|---|---|
| `localization.h` | `wxLanguage` (5 lines) | interface | own `Language` type holding the locale code (`TranslationInfo::locale` exists) | ~6, low |
| `localization.cpp` (changed by upstream in 5 of the last 11 releases) | `wxZipInputStream`, `wxLogCollector`; `wxUILocale` (language list, system language, right-to-left); `wxTranslations` with a generated MO file; macOS menu titles through `wxApp` | implementation | own ZIP reader and system language lookup; the wx-only part moves to `ui/localization_wx.cpp` | ~130, of which ~70 moved; the highest risk |
| `config.h` | `wxSize` twice, `wxPoint`, `wxString panelLayout`, `wxLanguage`, `ColorTheme` (= `wxApp::Appearance`) | interface | small own types | ~10, low |
| `config.cpp` | `wxUILocale` in the language read/write code, 9 `wxLANGUAGE_*`, 3 `wxPoint()`, `wxColor` as hex text, `getDpiScalePercent()` (14 lines) | implementation | the same types; a UI scale value set by the app | ~35, medium (file format) |
| `ui/file_grid_attr.h`, `ui/tree_grid_attr.h` | `wx+/dc.h`, only for `dipToWxsize()` (7 lines) | interface, through `config.h` | the UI scale value | ~9, low |
| `ui/cfg_grid.h` | `wx+/grid.h`, `wx+/dc.h`; `wxColor` in `ConfigFileItem` | interface, through `config.h` | the data types move to a new `ui/cfg_grid_attr.h`, as upstream did for the tree grid | ~75 moved, low |
| `base_tools.*` | none of its own, only through `config.h` | | none | 0 |
| `base/icon_loader.h`, `.cpp`, `_mac.cpp`, `_win.cpp` | `extractWxImage()` twice | interface | moves to `ui/icon_loader_wx.*`; the engine returns `ImageHolder` | ~45, low |
| `afs/native.cpp` | through `icon_loader.h` | | none | 0 |
| `icon_buffer.*` | `wxImage` throughout, `wx+/image_resources.h` | interface | unchanged, dropped from the engine's file list | 0 |
| `afs/abstract.h` | `wx+/image_holder.h`, which is free of wx | interface | kept, on the allow-list | 0 |

Rejected: splitting `GlobalConfig` into an engine and a UI half (a second UI must read and write the same `GlobalSettings.xml` without losing settings, and the churn is large), and a second, wx-free copy of `localization.cpp` (the two would drift apart).

**Design rules.**
1. New code goes into new files. Code moved out of upstream files keeps its text and order.
2. The size, position and colour types keep wx's member names (`x`, `y`, `IsOk()`, `Set()`, `Red()`) and convert to and from wx types through constrained templates that include no wx header, so most call sites in `ui/main_dlg.cpp` stay as they are (about 5 changed lines expected; explicit helpers instead would cost about 12).
3. The engine never changes the process locale. `wxUILocale::UseDefault()` moves to the wx side and must still run before `localizationInit()`: number formatting on Linux depends on it.
4. `setLanguage()` calls a registered hook, so its three callers stay unchanged and wx's own strings still follow.

**Steps.**

| # | Step | Files (one owner each) | Done when | The reviewer looks at |
|---|---|---|---|---|
| 1 | Tests that pin today's behaviour, written against the wx engine | `Tests/sync/test_config.cpp`, `test_localization.cpp`, fixtures, `run.sh` (path to `Languages.zip`) | golden `GlobalSettings.xml`, `.ffs_gui` and `.ffs_batch` round-trip byte for byte (layouts, colours, old format versions); all 33 `.lng` files plus English are listed with locale, plural forms and right-to-left; a table of wx's dialect mapping is recorded | whether the fixtures really come from the old code (Windows layout goldens may need a running wx app and can follow in 4c) |
| 2 | Build skeleton and check | both makefiles, `platform.mk`, new `.github/build/check-engine-no-wx.sh`, stubs of all new `.cpp` files | `FFS_ENGINE_ONLY=1` skips `wx-config`, the colour hook probe and the "no wxWidgets" errors and adds `pkg-config --libs gtk+-3.0` on Linux; `icon_buffer.cpp` is off the engine list; the check reports today's offenders against an allow-list | the `make -n -B` diff before and after |
| 3 | Interfaces (needs 1, 2) | `localization.h/.cpp` (thin conversion only), the language lines of `config.*`, `RealTimeSync/config.*`, `ui/main_dlg.*`, `ui/version_check.cpp`, both `application.cpp` (hook and scale calls), new type headers | the apps build and behave as before, step 1 green | type semantics: unknown language, invalid colour, default size 0 |
| 4a | ZIP reader and system language (can start at once: new files only) | new `zen/zip_reader.*`, `zen/system_language.*`, their tests | reads the shipped `Languages.zip` with the CRC checked; corrupt or truncated archives and subfolders fail cleanly; the language lookup matches step 1's table | bounds checks; the lookup on each platform |
| 4b | Localization internals (needs 3, 4a) | `localization.cpp`, `ui/localization_wx.*`, the include of `localization_mac.h` | no wx in `localization.*`; step 1 green; menus switch language on macOS, also back to English | moved code compared line by line; the order of initialization |
| 4c | Config types (needs 3) | `config.*`, `ui/*_attr.h`, `ui/cfg_grid.*`, `ui/main_dlg.cpp`, `wx+/darkmode.*` | no wx in `config.*`; golden files identical | column widths on Windows at 150% |
| 4d | Icons (needs 2) | `base/icon_loader*`, `ui/icon_loader_wx.*`, `icon_buffer.h` (one include), `ui/sync_cfg.cpp` (one include) | the existing icon tests pass; no wx in `base/` | the main-thread rule for GTK; downscaling on Windows |
| 5 | Join (needs all) | makefiles, `run.sh`, workflows, docs; the allow-list is deleted | `make engine` is free of wx by default; `Tests/sync` builds and links without wx on Linux (both compilers), both macOS architectures and Windows | that the check fails on a deliberately added wx include |

Byte-identical rule: in steps 1 to 5 every existing Linux compile command of the app targets stays identical. It bends in three places, each shown by a `make -n -B` diff that contains nothing else: compile lines added for new files; the two link lines with the added objects; `-lz` for RealTimeSync, whose makefile has no zlib flag today. The command lines of `make engine` itself change on purpose. App and engine can still share object folders (make does not track flags, and engine code tests no `__WX*` macro).

**Staffing** (by the owner's rule of 2026-12-29: several agents for independent work, an own agent for a shared piece). First, in parallel, three agents: a test engineer (step 1), a build engineer (step 2) and engine engineer A (step 4a, new files only). Then one agent, engineer B, for step 3: short, but it touches the files everyone needs, so nothing else runs on them. Then the fan-out with three agents: 4b (A continues), 4c (B continues), 4d (engineer C, who can start right after step 2); no file appears in two of these. The build engineer does the join (step 5) and owns the makefiles throughout; the other steps only fill the stubs of step 2. A fresh reviewer per step; 4b and 4c at high effort; 4d also needs a look on macOS and on Windows.

**The interface M6 will need.** Already free of wx: `compare()`, `synchronize()`, `extractCompareCfg()`, `extractSyncCfg()`; `ProcessCallback` and `PhaseCallback` (progress, status, warnings, errors with retry or ignore); `StatusHandler` with cancel and statistics; `initAfs()`/`teardownAfs()`, the password callback, `log_file.*`, `ffs_paths.*`. Fixed in M5: config load and save including `GlobalConfig`; the language list, current and default language, switching; the colour theme setting and the window layout types; file icons as `ImageHolder`, with a new function that turns a native icon into pixels. Left for M6: `ui/file_view.*` (no wx identifier, can move as it is); `ConfigView` in `ui/cfg_grid.*` and the batch flow in `application.cpp` need extracting (`ui/batch_status_handler.cpp` has only 3 lines with wx); `IconBuffer`'s worker and cache, `Icons.zip` loading, `version_check.cpp`, sounds. Out of scope for M5: RealTimeSync without wx, removing GTK from the Linux icon loader, a stable C interface, a shared library, any Slint code.

**CI and proof.** On all platforms, without a new job: after the existing engine builds, `check-engine-no-wx.sh` reads the `.d` files (no header under `wx/`, and only `image_holder.h` from `wx+/`) and `nm` (no undefined wx symbol); `Tests/sync` then links without wx libraries. On Linux, real absence: the clang + libc++ entry of `sync-tests.yml` stops building wxWidgets and gets its own cache key. Path filter: `sync-tests.yml` drops `wx+/**` (keeping `image_holder.h`) and swaps `cfg_grid.h` for `cfg_grid_attr.h`, so changes to the UI alone no longer start it. Expected cost on the self-hosted Mac: seconds per architecture for the check.

**Risks and open questions.**

| Question or risk | Recommendation |
|---|---|
| wx's rules for the system language are unverified (Linux environment variables, the preferred languages of macOS and Windows) | compare step 4a with wx in a one-off program on each platform before 4b |
| `Language Code` values the engine doesn't know | accept any well-formed code and fall back to English, as `setLanguage()` does today |
| Old settings (before 2022-04) name languages by description | keep them readable through a small table in a new file |
| The official app may share the settings file | the golden files decide; any byte difference blocks the step |
| GTK stays in the Linux engine (the icon loader) | accepted for M5; decided with the Slint spike (owner's question) |
| `libffs_engine.a` still includes three headers from `ui/` | accepted; moving them would cost merges for no gain |
| Link libraries missing on macOS or Windows once wx's own list is gone | expected in step 5; added explicitly to the engine block |

## Known risks

- **No Mac or Windows machine in the development container.** macOS code is verified only by CI runs, which makes each iteration slow. Step M1.2 exists to shrink that loop.
- **C++26 with libc++.** The code targets libstdc++; some library features may be missing in libc++ and need small fallbacks in `zen/legacy_compiler.h`.
- **Upstream merges.** Every platform branch added to an upstream file can conflict on the next release import. The file rules above keep that to the edges of each file.
- **Behavior upstream never published** (how the official Mac and Windows builds treat permissions, case sensitivity, locked files). Where it matters, behavior is checked against the official binaries and the manual, and recorded in `PROGRESS.md`.
