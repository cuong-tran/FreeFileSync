# Progress

Running log for the multi-platform port. The plan is in [`docs/PORTING_PLAN.md`](docs/PORTING_PLAN.md).

## Status

| Milestone | Step | State | Commits | Review |
|---|---|---|---|---|
| M1 Foundation | Plan and architecture | done | | n/a (docs) |
| M1 Foundation | 1. Platform macros, `Tests/zen` | done | `d1e9037^..128099a`, fixes `584a353^..90c338a` | 8 findings: 7 fixed, 1 kept |
| M1 Foundation | 2. Clang + libc++ on Linux | done | `9a0f61e^..8f3c1fd`, fixes `f36f54a`, `62e5860`, `8b96471`, `bbfdcb8`, `b12fa57`, `a2ac5e0`, `a3a3741` | 6 findings: 5 fixed, 1 kept |
| M1 Foundation | 3. macOS dependency builds in CI | done | `8f3c1fd..5ef2d42`, fixes `93c562e^..c28f8f2` | 7 findings: all fixed |
| M1 Foundation | Pull request | merged as [#11](https://github.com/cuong-tran/FreeFileSync/pull/11) (squash, `9b6221a`); `dev` restarted from `main` | | bot review: 1 doc fix (`1cf3840`), 3 findings not valid |
| M2 Sentry | 1. Interface, empty implementation, sentry-native build, Makefile switch, init | done | `cf27254^..304f86f`, fixes `7c0f9bc`, `07ce91b`, `c48509d`, `51829b2` | 10 findings: all fixed |
| M2 Sentry | 2. Scrubbing, opt-out, first-start notice, test crash, symbol upload | done | `304f86f..51829b2`, fixes `c2b91b5^..b80eb4e` | 9 findings: all fixed |
| M2 Sentry | Pull request | merged as [#12](https://github.com/cuong-tran/FreeFileSync/pull/12) (squash, `fea5409`) | | no review threads |
| M3 macOS | 1. `zen` core compiles and `Tests/zen` passes on macOS | done | `a0b5c3f..50065e4`, fixes in `50065e4..292907c` | 8 findings: all fixed |
| M3 macOS | 2. `zen` features: FSEvents watcher, recycle bin, shutdown, network | done | `50065e4..292907c`, fixes `292907c..f5c9b53` | 8 findings: all fixed |
| M3 macOS | 3. `afs/native`, `base/`, paths; engine builds, `Tests/sync` | done | `b4b35bb..3289e88`, fixes `f3e2601..bd9f1bf` | 7 findings: 6 fixed, 1 kept |
| M3 macOS | 4. `wx+/`, `ui/` without GTK; app bundles | done | `bd9f1bf..1152282`, fixes `1152282..83f890e` | 9 findings: all fixed |
| M3 macOS | 5. DMG job, Sentry on macOS, UI smoke test | done | `83f890e..bf0ef72`, fixes `d284031..8420f50` | 7 findings: all fixed |
| M3 macOS | Pull request | merged as [#13](https://github.com/cuong-tran/FreeFileSync/pull/13) (squash, `5b2dbe1`) after all checks passed | | no review threads |
| CI | macOS jobs on the owner's self-hosted runner (label `self-hosted`) | done, merged as [#15](https://github.com/cuong-tran/FreeFileSync/pull/15) (squash, `b4617dc`) after all checks passed | `79879b9..2d06b25` | two reviews, 16 findings, all fixed |
| M3 macOS | Fixes from the first test on a real Mac (`docs/MAC_TEST_REPORT.md` on branch `mac-test-report`) | done, merged as [#14](https://github.com/cuong-tran/FreeFileSync/pull/14) (squash, `a108fff`) | `5b2dbe1..mac-test-fixes` | review by a separate reviewer session on the PR: 11 findings, all fixed; branch rewritten once to drop 8 stray `.d` files (owner's instruction) |
| Review | [#14](https://github.com/cuong-tran/FreeFileSync/pull/14) `mac-test-fixes` (fixed by another session of the owner's) | review loop finished at `c06fbaf` (after a second pass for fixes from testing on a real Mac): 5 rounds, 14 findings (13 fixed, 1 withdrawn), all checks green, no conflicts. GitHub refused the approval (same account as the author); a comment on the PR stands in for it. Not merged by this session | | |
| M4 Windows | 1. Toolchain and dependency cross builds | done, merged into `dev` from [#16](https://github.com/cuong-tran/FreeFileSync/pull/16) (`eea4aac`) after all checks passed | `7b09b27..cf21eba` plus CI fixes `e9b1289`, `6671a39`, `8e7b699`, `da501a6`, `86643a6`, `61cfd6f`, `21fdca3`; review fixes `3220dc5^..7b9ca8f` | two reviews (Opus, high), 11 findings: all fixed |
| M4 Windows | 2. `zen` core with UTF-16 boundary and long paths | done, merged into `dev` from [#18](https://github.com/cuong-tran/FreeFileSync/pull/18) (`db8e9bb`); all checks green except the Linux "Sentry build" job, red on every branch since the runner image changed (see Open issues) | `2012488..0d463a7`, review fixes `0d463a7..97faf89` | four reviews (Opus, high), 18 findings: 12 fixed, 6 recorded for step 5 |
| M4 Windows | 3. `zen` features: watcher, recycle bin, shutdown, sockets | done, merged into `dev` from [#21](https://github.com/cuong-tran/FreeFileSync/pull/21) (`c044416`) after all checks passed; windows-2025 zen tests 48 cases, 2434 checks, 0 failures, watcher tests 20 of 20; sync engine 160 checks on Ubuntu | `dev..ab7d99e`, review fixes up to `f90adba` | five reviews (Opus, high), 26 findings: 22 fixed, 2 optional nits and 2 limits recorded |
| M4 Windows | 4. `afs/native`, `base/`, paths, engine and `Tests/sync` | done, merged into `dev` from [#22](https://github.com/cuong-tran/FreeFileSync/pull/22) (`acbc09f`) after all checks passed; sync tests: windows-2025 49 cases, 588 checks; Wine 518 checks, 10 parts skipped; macOS 40 cases, 488 checks; Ubuntu 37 cases, 306 checks; 0 failures; ZIP tests pass on all | `dev..d28d2df`, review fixes up to `5d51d27` | four reviews (Opus, high), 19 findings: 17 fixed, 2 open nits |
| CI | Sentry test stops the apps with SIGKILL only (flaky `c-setting-RealTimeSync` on macOS) | done, merged into `dev` as [#23](https://github.com/cuong-tran/FreeFileSync/pull/23) (squash) after all checks passed | `6610377` | one review (Opus, high): no findings, 1 older nit noted |
| CI | `try/**` workflow for the self-hosted Mac (`mac-runner.yml`), fork approval setting, docs | done, merged into `dev` as [#28](https://github.com/cuong-tran/FreeFileSync/pull/28) (`e741681b`, 2026-12-27, all 32 checks green at `af461110`; the shared `check-mac-apps.sh` ran app checks, app starts and the batch run for both architectures in `macos-build.yml`, x86_64 under Rosetta 2; the last fix, the salt race in `mac-runner.sh`, was read by the coordinator); green run 52068562876 on the Mac (all build and test steps, app starts, batch run, about 11 minutes with a library rebuild), red proof 52069913902 (one zen test broken: named, other test steps ran, job green); review fixes in progress | `8a495c6` | first review (Opus, high): security and privacy sound; 2 important findings (a failing ZIP test is reported under a wrong name; any failing test step counts as the expected red, also without a failing test), 4 nits |
| CI | Runner moved on the Mac mini: local library cache tied to the checkout folder | done, merged into `dev` as [#25](https://github.com/cuong-tran/FreeFileSync/pull/25) (`3356913`) after all checks passed; proven on the Mac for both architectures (rebuild, restore from a salted entry, app starts, sync tests); the same fix for `main` is in preparation | `87cd196`, `b565134` | two reviews (Opus, high): 3 findings fixed (the path hash was printed in public logs: now salted and never printed), 3 nits go into #28 |
| CI | The Mac mini's login name was printed in public sync test logs (job-level `CCACHE_DIR`, `SYNC_TEST_OBJ` shown before the masking step) | done, merged into `dev` as [#26](https://github.com/cuong-tran/FreeFileSync/pull/26) (`781ca21`); confirmed in its Mac logs (no unmasked home path, neither variable at job level); three macOS checks were red on the stale library cache (#25); the same fix for `main` is merged as [#27](https://github.com/cuong-tran/FreeFileSync/pull/27) (squash, `4a972f8`) with the owner's OK; 60 old runs show the name | `91102e6` | one review (Opus, high): no important findings, 2 lint nits follow with the `try/` workflow |
| CI | Disk images on the self-hosted Mac: time limits for every `hdiutil`/`diskutil` call (`time-limit.pl`), the owner's preferences restored before the disk-image stage, a trial image in setup, `DiskImage` for the tests | in review: draft [#33](https://github.com/cuong-tran/FreeFileSync/pull/33) into `dev` (CI engineer subagent, `claude/mac-disk-image-limits`, `0e4c04bf`; one green `try/` run: zen 1,774 checks, sync 504, ZIP 15). First review: 1 important finding (a restore of the preferences that runs out of time loses the saved copy), 4 nits; the fix round starts after the usage reset of 2026-12-29 | `0e4c04bf` | 1 important, 4 nits: open (notes: `pr33-disk-image-limits-review1.md`) |
| M4 Windows | 5a. `wx+/`, `ui/`, both apps build and start, UI security items | done, merged as [#24](https://github.com/cuong-tran/FreeFileSync/pull/24) (merge commit `f9595bc0`, 2026-12-27, all 33 checks green at `4f099457`; branch `claude/m4-windows-apps`); both apps start on windows-2025 and close cleanly, the batch mirror job passes, screenshots in the run's artifacts; sync tests there 52 cases, 986 checks, zen tests 50 cases, 2443 checks (runs before the PR) | | four reviews (Opus, high; the first by two reviewers in parallel), 30 findings; the last one, a narrow check of `e9c866b`, has no blocker; first review: 18 findings, 7 important, fixed at `a2df520` (windows-2025: zen tests 2,466 checks, sync tests 1,294 checks, 0 failures); second review: 16 closed, 2 partly, 5 new (1 important), fixed at `04e11a3` (windows-2025: sync tests 1,537 checks, zen tests 2,465 checks); third review: everything closed except the inner-interpreter check (5 more bypasses by spelling), fixed at `e9c866b`; the last commit `4f099457` changes tests only |
| M4 Windows | 5b. review nits of 5a, `%csidl_...%` and `[volume name]` paths, zip package with launchers, "safely remove" | done, merged as [#30](https://github.com/cuong-tran/FreeFileSync/pull/30) (merge commit `0f36ee16`, 2026-12-28, 33 checks green and 1 skipped at `e89933b2`; branch `claude/m4-windows-package`; all seven workflows green on `dev` for the merge commit). windows-2025: zen 57 cases, 2,729 checks; sync 54 cases, 2,013 checks; ZIP; apps from the unpacked zip. Wine: zen 2,146 checks, sync 1,592 checks. Artifact `FreeFileSync-14.13-windows-x86_64.zip`, 17.6 MB (a CI artifact only: the license question is open) | `0417f04e`, `bbd37c7b`, `ef258dc0`, `152cfb4c`, fixes `43d49554..e89933b2` | 6 reviews, 24 findings: all fixed or decided (table below); the last fix (`55426fb6`) read by the coordinator |
| M4 Windows | 5c. Sentry for Windows: sentry-native with Crashpad for llvm-mingw, `crashpad_handler.exe` in the package, PDB files for `sentry-cli`, a Windows version of `Tests/sentry` | in progress: all four stages pushed (`a20b14ef`, 2026-12-29: PDB files with matching debug IDs, `Tests/sentry/run-windows.sh` with 13 scenarios, all passed on windows-2025, 11 under Wine and 2 counted skips; a counter-check with three protections broken fails 5 scenarios on both), review fixes under way (paused 2026-12-28 after stage 2 of 4; Windows engineer, branch `claude/m4-windows-sentry`, draft [#32](https://github.com/cuong-tran/FreeFileSync/pull/32), head `f924a025`, 36 checks passed, 1 skipped). Stage 1: the cross build. Stage 2: both apps of a `FFS_SENTRY=1` build start from the zip on windows-2025 and under Wine, a crash leaves a dump, "don't send" deletes them, nothing in the registry; default builds unchanged (`make -n -B`). Not shown: that anything arrives at an endpoint. Open: stage 3 (PDB files, `sentry-cli`), stage 4 (`Tests/sentry` for Windows) | `8b52cb5f`, `8b52cb5f..f924a025` | first review at `a20b14ef` (2026-12-29): 2 important, 7 nits, with the Windows engineer (table below) |
| M3 macOS | Leftovers: RealTimeSync dependency files, rebuild-everything fix in the Makefile, icon prerequisite, CONTRIBUTING.md | done, merged as [#19](https://github.com/cuong-tran/FreeFileSync/pull/19) (squash, `7f7f832`) with the owner's OK; all checks green except the Linux "Sentry build" job (red on every branch) | `bdfb1bc..98052f0` | two reviews (Opus, high), 3 nits fixed, 2 kept |
| CI | Linux "Sentry build": options-dialog scenarios blocked by upstream's 14.14 update dialog | done, merged into `dev` as [#20](https://github.com/cuong-tran/FreeFileSync/pull/20) (squash) after all checks passed | `86f0ac7`, `90ade20`, `8ea1a84` | two reviews (Opus, high): 3 nits fixed |
| M3 macOS | Remaining findings of the first real-Mac test (F4 assert, F9, F10, F11, F13, F16, F18) | done, merged as [#17](https://github.com/cuong-tran/FreeFileSync/pull/17) (squash, `3e3821e`) after all checks passed, with the owner's OK | `9d3dab8..6fd877b` | two reviews (Opus, high), 9 findings: 7 fixed, 2 kept |

## Paused

Not paused. Resumed on 2026-12-29 at about 02:20 (UTC+7) on the owner's word ("continue, but pause when weekly limit reach 95%"): the stop line is 95% of the weekly usage (87% at the restart, reset 2026-12-29 18:00 UTC+7). The Windows engineer works on stages 3 and 4 of step 5c. The pause before: 2026-12-28 at about 09:15 (UTC+7) at the owner's request, at 80%.

State at the pause:
- `main` = `6614dbc1` (#29; at the pause `6b7cce59`, #31). `dev` is green for the merge of step 5b ([#30](https://github.com/cuong-tran/FreeFileSync/pull/30), `0f36ee16`, all seven workflows); later commits on `dev` change `PROGRESS.md` and `CLAUDE.md` only.
- [#32](https://github.com/cuong-tran/FreeFileSync/pull/32) (step 5c, draft into `dev`): head `f924a025`, stages 1 and 2 of 4 done and green, everything pushed, no temporary branch left. Not reviewed yet. Auto-fix is off (auto mode blocked the call; the owner is asked).
- [#29](https://github.com/cuong-tran/FreeFileSync/pull/29) (runner cache fix for `main`): merged into `main` on 2026-12-29 with the owner's OK (squash `6614dbc1`, 21 checks passed, 1 skipped at `444bb21f`); `main` merged back into `dev` (`2e4e9be7`, no content change).
- Both engineer sessions are idle with nothing uncommitted. Hand-over notes in the notes folder: `m4-step5c-windows-report.md` ("Status at pause": test counts, what is proven, the next steps of stages 3 and 4, the tricks of the cross build, how the trial runs work, the text for `CLAUDE.md`) and `mac-disk-image-hang-2026-12-27.md` (findings, the four diagnosis commands, the proposed changes file by file; the library jobs of `macos-build.yml` use disk images too, because they run the zen tests).

To resume: check the usage; send the Windows engineer the go for stage 3, then stage 4; one Opus review of #32 when stage 4 is done; fixes, merge into `dev`, the step 5c text into `CLAUDE.md`. Then the M4 milestone pull request `dev` into `main` (upstream integrator check, text by the test and release subagent, owner's OK).

Waiting for the owner: Auto-fix for #32; whether the macOS engineer does the `hdiutil` follow-up (time limits in cleanup and tests, preferences restored first, a trial image in setup); the license texts in the packages (see "Needed from the repository owner"); upstream 14.14; the conflict-warning decision; the checks on hardware.

## Team

Set up on 2026-11-30 as a coordinator with two engineer sessions. Since 2026-12-29 the owner leaves the staffing to the coordinator: each task goes to a subagent or a session, whichever suits, with a role, model and effort of its own, and the two engineer sessions may be handed over to subagents. Unchanged: the coordinator integrates, writes `PROGRESS.md`, `CLAUDE.md` and `docs/PORTING_PLAN.md`, answers for the work and reports; every step is reviewed by a fresh reviewer that never reviews its own work; one writer per file at a time; merges into `main` only with the owner's OK.

| Role | Who | Work |
|---|---|---|
| Coordinator | this session | plan, staff, integrate across platforms, keep `dev` green, report |
| Windows engineer | session `windows-eng`, Opus 5.5 high, kept until step 5c is merged (it has the context of the cross build and the trial runs) | M4 step 5c on `claude/m4-windows-sentry`, draft #32 into `dev`; owns the shared build files while it works |
| CI and runner engineer | subagent in a worktree, Opus 5.5 medium, per task | scripts and workflows under `.github/`: first task the disk-image follow-up (time limits for `hdiutil` in cleanup and tests, preferences restored before the disk-image stage, a trial image and leftover check in setup for every job that uses images, also the library jobs), from the notes `mac-disk-image-hang-2026-12-27.md`; tried on a `try/` branch |
| macOS engineer | subagent in a worktree, Opus 5.5 high, when there is Mac work (the session `mac-eng` is retired: no open task, its notes are in the notes folder) | `*_mac.*` files and `ZEN_MAC` branches; Mac checks of shared-code changes |
| Engine engineers (M5) | subagents or sessions per step, Opus 5.5 high; a Plan subagent first | the engine without wx: inventory in `CONTRIBUTING.md`, one step per wx dependency, all three platforms kept green |
| Reviewer | a fresh Opus 5.5 subagent per step and per fix round, high effort (a narrow check of a small fix: medium) | code review of every step's range; never reviews its own work |
| Test and release engineer | Sonnet 5.5 subagent per checkpoint, high effort | CI triage, tryouts on the devices (GitHub's `windows-2025` runner and Wine for Windows apps; CrossOver for console programs only), milestone PR preparation |
| Upstream integrator | Sonnet 5.5 subagent, medium effort | checks for upstream releases and keeps `dev` level with `main` before each milestone PR (an import only when the owner asks) |

No Windows machine is available (the Parallels entries in the home folder point to a missing VM, no Docker or Wine): Windows builds and tests run in GitHub Actions (Wine on ubuntu, `windows-2025`); the owner is installing CrossOver on the Mac as an extra local device, used only with exes from this repository's CI, in a bottle of its own (`ffs-test`).

## Mac test report (2026-11-25/26)

`docs/MAC_TEST_REPORT.md` and 47 screenshots are on branch `mac-test-report` (`89bf541`), from a manual test of `main` (`5b2dbe1`) on the owner's Mac (macOS 27.2, Xcode 27.2). Most of the checklist passed (batch from Finder, modal-dialog guards, Dock progress, real syncs, exFAT, RealTimeSync, Sentry tests). Findings F1 to F18. Another session of the owner's fixes them on branch `mac-test-fixes` ([#14](https://github.com/cuong-tran/FreeFileSync/pull/14), based on `main`): F1 to F8, F12, F15, F17. It overlaps with `dev` (self-hosted runner work) and a trial merge conflicts in 8 files: `build-libidn2.sh`, `common.sh`, `check-mac-app-starts.sh`, `macos-build.yml`, `base/db_file.cpp`, `CLAUDE.md`, `README.md`, `PROGRESS.md`. Whichever lands second merges `main` and resolves them (F1 and F12 are fixed on both). That branch also contains eight stray `FreeFileSync/Source/*.d` dependency files that should not be committed.

- Blocker with Xcode 27: F1 `base/db_file.cpp` needs `<sys/types.h>` (fixed in the self-hosted runner work, since CI on the Mac needs it).
- Major: F2 RealTimeSync cannot find FreeFileSync when macOS runs it translocated; F3 Gatekeeper (ad-hoc signing: "Open Anyway" in System Settings, right-click Open no longer works); F4 message boxes drop wrapped detail paragraphs (update notice, crash-report notice); F5 stale colors after a live light/dark switch; F6 no Edit menu, Cmd+V fails in dialogs.
- Minor and cosmetic: F7 default exclude filter lacks macOS entries (`.DS_Store`); F8 Windows/Linux texts; F9 untranslated standard menu items; F10 small default window; F11 dark-mode details; F12 libidn2 mirror with an expired certificate (fixed with the runner work); F13 icon; F14 unsaved config lost after a language change; F15 to F18 tooling, release name, accessibility.

## How the work runs

- The coordinator plans, writes task instructions and reviews. Coding is done by sub-agents (Opus, high effort).
- After each coding step: `/code-review medium <range>`, findings go to a fix agent, and the findings are listed below with their outcome.
- Commit and push to `dev` after every step. One PR from `dev` to `main` per milestone. The coordinator watches the PR, fixes CI failures and valid review findings, squash-merges it once all checks pass, recreates `dev` from `main` and continues with the next milestone (owner's instruction of 2026-11-24; before that, work paused at each PR).

## Decisions

| Date | Decision | Why |
|---|---|---|
| 2026-11-23 | Order: foundation, Sentry on Linux, macOS, Windows, engine library, Slint | The first Mac build to be tested should already report crashes; Sentry can be built and verified locally on Linux first. |
| 2026-11-23 | macOS is built on a macOS runner (arm64 native, x86_64 via `-arch`), not cross-built from Linux | Cross-compiling needs Apple's SDK, which cannot be redistributed. Musikku's Linux cross build works because it is a JVM app; its macOS DMG job is reused as the model for packaging. |
| 2026-11-23 | Windows is cross-built from Linux with llvm-mingw and tested under Wine plus a Windows runner | Verifiable in the development container; one toolchain family (clang + libc++) for both new platforms. |
| 2026-11-23 | Platform macros `ZEN_LINUX`/`ZEN_MAC`/`ZEN_WIN`, derived in `zen/build_info.h` | Upstream's own names; no build flag to forget. |
| 2026-11-23 | Linux code stays in the upstream files; other platforms go in `*_mac.*`/`*_win.*` files or small `#if` branches | Keeps upstream release merges workable. |
| 2026-11-23 | Sentry is opt-in at build time (`FFS_SENTRY=1` plus DSN), with an empty implementation otherwise | Same full/FOSS split as Musikku; a build without the secret has no tracking code. |
| 2026-11-23 | Apps are ad-hoc signed, not notarized | No Apple Developer ID available yet. |
| 2026-11-23 | Local `dev` was replaced by `origin/dev` (the old local commits are the pre-rewrite copies of PRs 1–7, kept on local branch `dev-local-stale`) | The remote branch is the current history. |
| 2026-11-23 | macOS compiler: Apple clang from Xcode 26.x (libc++ 20), not Homebrew LLVM | The CI probe showed it accepts `-std=c++26` and compiles the portable `zen` headers unchanged; no C++ runtime has to ship in the app. Xcode 16.4's libc++ 19 lacks `std::jthread`. |
| 2026-11-23 | macOS deployment target 13.3 | Oldest version Apple's libc++ allows for `std::to_chars(double)` and `std::format`, which `zen` uses. |
| 2026-11-23 | Third-party libraries on macOS are static: OpenSSL 3.5.9, libssh2 (pinned commit), libidn2 2.3.8, curl 8.21.0, wxWidgets 3.3.4 | Simple app bundle; nothing can leak in from Homebrew (host architecture only). curl verifies certificates against the macOS trust store. |
| 2026-11-23 | libidn2 is built for both Mac architectures instead of using Apple's IDN in curl | `zen/socket.h` calls libidn2 directly, so one library serves both and the Linux code path is kept. |
| 2026-11-23 | `Resources/Animal.dat`: ship an own image, do not copy it from the official binaries | It is missing from the source zip; the license of upstream's artwork in the binary packages is unclear. |
| 2026-11-23 | Commits are authored as `Cuong-Tran <16017808+cuong-tran@users.noreply.github.com>` | Asked by the owner; the address of their existing commits on `main`. |
| 2026-11-24 | After each merged milestone PR, `dev` is recreated from `main` | The PRs are squash-merged and the remote `dev` branch is deleted on merge. |
| 2026-11-24 | Crash reports: nothing is uploaded until the user has answered the first-start notice; its default choice is to send. Batch runs with no stored answer send nothing. `FFS_NO_CRASH_REPORT=1` always wins | A Sentry build must not upload before the user knows; stricter than the plan's plain opt-out. |
| 2026-11-24 | sentry-native 0.17.6, static, Crashpad backend, curl transport, in its own prefix `.build/sentry` | Cached separately from the other libraries; built only for `FFS_SENTRY=1`. |
| 2026-11-24 | macOS path comparison is always case- and Unicode-normalization-insensitive, whatever the volume | APFS/HFS+ default and what upstream's header documents; deterministic. A case-sensitive APFS volume is treated as insensitive. |
| 2026-11-24 | Case mapping on macOS is per code point, as on Linux ("ß" stays "ß") | Changed during the review fixes from Core Foundation's full mapping, so comparisons behave the same on both platforms. |
| 2026-11-24 | macOS file copies use the portable read/write loop, not `clonefile`; extended attributes and ACLs are copied separately | Keeps the progress callback and byte counts identical to Linux. |
| 2026-11-24 | Floating-point `from_chars` falls back to `strtod_l` in the C locale where libc++ lacks it (macOS before 26) | Chosen by libc++'s availability macro; matches libstdc++ and libc++ on 53 edge inputs. |
| 2026-11-24 | Milestone PRs are squash-merged by the coordinator once all checks pass, without waiting for the owner | Asked by the owner. |
| 2026-11-24 | Work was paused by the owner at the end of M3 step 2 and resumed the same day | |
| 2026-11-24 | macOS: extended attributes are copied only to volumes that support them natively | Otherwise macOS writes visible `._name` sidecar files, which the next comparison would treat as extra files. |
| 2026-11-24 | macOS: copying permissions copies the source's explicit ACL entries and keeps entries the target inherited from its folder | Replacing the whole ACL would remove access the target folder grants by inheritance. |
| 2026-11-24 | The engine has no slot for a file's creation time, so it is not copied on macOS | The AFS interface carries only the modification time; nothing was invented. |
| 2026-11-24 | Files that include AppKit are compiled as C++23, behind headers with standard types | The macOS 26 SDK's CoreGraphics headers are not valid C++26. |
| 2026-11-24 | Mac bundle ids are `io.github.cuong-tran.freefilesync` and `.realtimesync` | This is a fork; upstream's ids are not used. |
| 2026-11-24 | Scheduled pause at 23:00 UTC (06:00 UTC+7 on 2026-11-25) | Asked by the owner. |
| 2026-11-24 | The Mac apps are two bundles side by side, `FreeFileSync.app` and `RealTimeSync.app` | Same layout as the official Mac package. |
| 2026-11-24 | `Resources/Animal.dat` is an own image (a drawn cartoon cat, `.github/build/resources`), used by the Mac bundles and the Linux packages | It is missing from the source zip; upstream's artwork is not copied. |
| 2026-11-24 | macOS: a `.ffs_batch` opened from Finder while the app runs starts a new process that runs the job | macOS runs one instance per bundle; loading the job into the open window would not run it. |
| 2026-11-24 | macOS builds of this fork do not use upstream's online update check | It would report this fork's builds to upstream's server with values it does not expect and point users at upstream's package. Linux keeps upstream's behavior. |
| 2026-11-25 | Work resumed after the pause of 2026-11-24 23:00 UTC | Owner said continue. |
| 2026-11-25 | macOS crash reports while reporting is off: uploads are disabled and stored dumps are deleted at start and when "send" is given later | sentry-native has no hook on macOS to discard a crash; a dump made while the user had opted out must never be uploaded. |
| 2026-11-25 | Pause before M4 so the owner can test the Mac apps on a real Mac | Asked by the owner. |
| 2026-11-25 | The macOS CI jobs run on the owner's self-hosted runner (their own Mac, label `self-hosted`); hosted runners stay as fallback and for pull requests from forks | Asked by the owner; hosted macOS runners were short of capacity. Rules for that machine: no fork code, nothing from the screen or home folder in logs or artifacts, no software installs or `sudo`, tests clean up after themselves. |
| 2026-11-25 | macOS: on volumes without native extended attributes (FAT, exFAT, some network shares), a `._X` file next to an existing `X` is not reported as an item by the native file system | On macOS 27 every file a provenance-tracked process creates (any downloaded app opened through Gatekeeper) gets `com.apple.provenance`, which such volumes store as `._X`; the app cannot remove it. Without this, each sync to a FAT or exFAT volume would show phantom target-only files. Finder treats these files the same way. Orphaned `._X` files stay visible. |
| 2026-11-26 | Only real AppleDouble files (checked by their header) are hidden as companions on volumes without native extended attributes | A user's ordinary file named `._X` must stay visible. A real AppleDouble `._X` beside `X` on an APFS side still cannot be mirrored to FAT/exFAT (macOS owns that name there); the exclude filter `*/._*` is the remedy. |
| 2026-11-26 | This session's reviewer sub-session reviews #14 and never pushes to its branch or merges it; an approval is given when the loop ends clean and green | Asked by the owner. GitHub may refuse the approval, since this session acts as the PR's author; a comment then states the result. |
| 2026-11-26 | `*/._*` is not in the macOS default exclude filter | It would silently skip users' own `._` files in every sync, including APFS to APFS; the APFS-to-FAT/exFAT limitation is documented with the filter as the remedy. |
| 2026-11-26 | Message boxes lay out their `wxRichTextCtrl` detail text after the dialog has its final size (macOS only) | wxOSX laid it out inside the partial repaint caused by hiding the caret when the focus moved to the button, so wrapped paragraphs were never drawn (F4). Reproduced on a Mac with a test program around the real `wx+/popup_dlg.cpp`. |
| 2026-11-26 | RealTimeSync looks for FreeFileSync next to its own bundle, then next to the untranslocated original (`SecTranslocate*`, looked up with `dlsym`), then through LaunchServices by bundle id | App Translocation runs a quarantined bundle alone from a read-only mount (F2); the Security functions have no public header, so a missing symbol only disables that step. |
| 2026-11-26 | Live light/dark switches are handled on `wxEVT_SYS_COLOUR_CHANGED` (macOS only), after wxWidgets' own handlers (`CallAfter`) | `wxAuiManager` resets its art to system colors in its own handler, so the app's caption colors must be applied after it (F5). Linux keeps upstream's behavior. |
| 2026-11-26 | Edit menu: stock ids for Cut/Copy/Paste/Select All, native `undo:`/`redo:` actions for Undo/Redo (`wx+/edit_menu_mac.mm`) | wxOSX maps only the former to first-responder actions; wx's Undo/Redo events go to the frame, not the text field, and are disabled during modal dialogs (F6). |
| 2026-11-26 | Edit menu commands that reach the frame (focus not in a text field) are handed to the focused window, first as the command, else as Cmd+<key>; with a text field focused, a local key monitor gives Cmd+X/C/V/A/Z and Cmd+Shift+Z to the menu bar before the window | Found on the owner's Mac with a key trace: AppKit takes Cmd+C/Cmd+A for the menu before the grids see them (they stopped working), and wxOSX turns a button mnemonic into a Cmd+letter key equivalent ("&Versioning" = Cmd+V), which the window offers before the menu bar. |
| 2026-11-26 | macOS: Options > Color theme applies at once, without restart or a new main window; "System" sets `NSApp.appearance` to nil (`wx+/darkmode_mac.mm`) | The live-switch handling (F5) redraws everything; wxOSX's `SetAppearance(System)` fixes the app to its current appearance instead of following the system. The official app also switches without a restart. |
| 2026-11-26 | The macOS default exclude filter adds Finder/Spotlight metadata (`.DS_Store`, `.Trashes`, `.fseventsd`, `.Spotlight-V100`, `.DocumentRevisions-V100`, `.TemporaryItems`), not `._*` | Only new configurations get it; saved ones keep their filter (F7). AppleDouble `._<name>` companions are already hidden by `afs/native.cpp` (PR #15), and `._*` would also hide users' own files of such names. |
| 2026-11-26 | macOS UI checks on a Mac without a person at it: a library injected with `DYLD_INSERT_LIBRARIES` (the ad-hoc signed apps have no hardened runtime) switches the app's own `NSApp.appearance`, sends synthesized key events and renders windows with `cacheDisplayInRect:` | Works with a locked screen, never changes the system appearance. Synthesized Cmd+V pastes even without an Edit menu, so it cannot reproduce F6's paste failure with a real keyboard. A test that swaps the general pasteboard must restore it in the same block: one early return lost the owner's clipboard content once. |
| 2026-11-30 | The owner restarted the work with a team of sessions (see Team) | Asked by the owner. |
| 2026-11-30 | Windows toolchain: llvm-mingw 20261117 (LLVM 23.1.6, mingw-w64 15, UCRT), x86_64 only for now | One clang + libc++ toolchain like macOS; the archive also has an aarch64 target, so `win-arm64` needs only an `FFS_TARGET` case, OpenSSL's ARM64 mingw target and a `windows-11-arm` runner to test (Wine on x86 cannot run it). |
| 2026-11-30 | Windows: zlib 1.3.2 is built (Windows has none) and shared by zen, libssh2, curl and wx | 1.4 was only three weeks old; one zlib, as upstream's `zlib_wrap.cpp` note asks. |
| 2026-11-30 | Windows OpenSSL: `no-shared no-module`, `OPENSSLDIR`/`ENGINESDIR`/`MODULESDIR` under `C:/Program Files` | No `legacy.dll` to ship; libssl loads `openssl.cnf` from `OPENSSLDIR` by itself, and a Linux build path there would be a folder any user can create on the current drive. CI fails if a library contains a build-machine path. |
| 2026-11-30 | Windows libcurl verifies against the Windows ROOT store (`--enable-ca-native`), with OpenSSL and libidn2 as on the other platforms (no Schannel, WinIDN, LDAP) | Counterpart of `--with-apple-sectrust`; nothing extra to ship for the store. It reads the store as it is and does not trigger Windows' on-demand root download, so the package keeps shipping `Resources/cacert.pem` (step 5). |
| 2026-11-30 | The Windows check program must import only Windows system DLLs (allow-list) | Proves static linking of libc++, winpthread and every library; a deny-list would let other mingw DLLs through. |
| 2026-11-30 | CrossOver 26.3 (Wine 11.0) on the owner's MacBook is an extra local Windows device, bottle `ffs-test`, CI-built exes only | Asked by the owner; CI (Wine 9.0 on ubuntu, `windows-2025`) stays the reference. It reports Windows 10.0.19045. |
| 2026-11-30 | The self-hosted runner is the owner's Mac mini (`Cuongs-Mac-mini`), not the MacBook the sessions run on | Found by the coordinator; the MacBook's free disk does not affect CI. UI checks on the MacBook must never make an app active, show it in the Dock or take drops (a test app once took the owner's CrossOver DMG and keystrokes). |
| 2026-11-30 | macOS: wxWidgets' own menu strings (application menu, Window menu, Edit/Undo/Redo) are translated from wxWidgets 3.3.4's catalogs, generated into `FreeFileSync/Source/localization_mac.h` by `.github/build/gen-mac-menu-translations.py` (fuzzy entries skipped) | The .lng files don't have them; Apple's own strings are in private AppKit tables (F9). |
| 2026-11-30 | macOS bundles declare the languages of Languages.zip in `CFBundleLocalizations` | AppKit's own texts (text field context menus) then follow the system language. |
| 2026-11-30 | macOS shortcuts: Cmd+L log, Cmd+R compare, Cmd+1/2/3 the three settings, Cmd+Return synchronize, Cmd+? help, Cmd+Shift+S Save As; the real Control+Tab swaps sides; menus say "About FreeFileSync" and "Settings…"; the F-keys keep working; tooltips show Mac notation and no F11 hint | F-keys need fn on Mac keyboards and F11 is Show Desktop; wxOSX maps Ctrl+Tab to Cmd+Tab, which the system keeps. |
| 2026-11-30 | macOS default main window 1400×880 points, at most 90 % of the screen; saved sizes still win | 900×600 left the folder path boxes about 150 pt wide (F10). |
| 2026-11-30 | macOS dark mode: only the overview percentage bars get dark colors | The other details in the report (gray "[Last session]" row, grid colors, empty progress title) are upstream's dark-mode design on every platform (F11). |
| 2026-11-30 | Mac icons are 1024 px PNGs in Apple's icon grid, made from the source zip's `Icons.zip` 128 px images with xBRZ (`.github/build/make-mac-icon.mm`, `.github/build/resources/<app>-macos.png`) | No larger source in the repository; nothing from the official binaries; macOS 26+ puts icons that don't fill the grid on a plate (F13). |
| 2026-11-30 | DMGs stay HFS+ in UDZO, made with `hdiutil -quiet`; disk images are detached by their own device, and only devices that `diskutil` reports as "Disk Image" are ever ejected | `diskutil image` makes only APFS or FAT, and APFS images on macOS 13.3 could not be proven; ejecting by mount point leaked attached images, and a name match alone could reach a real drive on the runner (F16, review). |
| 2026-11-30 | macOS image buttons get accessibility labels (drawn text, else the tooltip without shortcut hint); Compare and Synchronize are named "label, variant" | Overriding `accessibilityLabel` made AppKit drop titled buttons' names (F18). |
| 2026-11-30 | Windows path comparison uses Windows' own case table (BMP, ordinal, no normalization), so σ and ς differ there | Matches how NTFS sees names; a sync between two Windows folders must agree with the file system. |
| 2026-11-30 | Windows: `Zstring` stays UTF-8; paths reach Win32 only through `toWinApiPath()` (UTF-16, `\\?\` or `\\?\UNC\` for absolute paths) | One conversion point; long paths without the manifest. Names with unpaired UTF-16 surrogates (valid on NTFS) cannot be represented: they are listed with U+FFFD, and using them throws `FileError` (checked on windows-2025). |
| 2026-11-30 | Work paused by the owner for two days | |
| 2026-12-24 | Work resumed; engineers stay separate sessions, reviewers and the test/upstream roles are subagents of the coordinator | Asked by the owner. |
| 2026-12-24 | Windows `escapeCommandArg()` rejects arguments containing `"` with an error; arguments without one stay in cmd.exe's quoted state with each `%` taken out as `"^%"` | No escaping of `"` survives both cmd.exe's percent expansion (`%NAME:a=b%`) and a second parse by a `.cmd` target (BatBadBut). Local Windows names cannot contain `"`, so mostly remote names (SFTP, FTP, Google Drive, ZIP) are refused; also refused are names with characters that Windows' best-fit tables turn into `"` for ANSI programs (U+FF02 `＂`, U+2033 `″`, U+02BA, U+030E; on code page 874 also U+201E), which local names can contain. |
| 2026-12-24 | A user's command template that puts a macro inside a larger quoted string is refused on Windows (step 5) | `main_dlg.cpp` strips quotes only around an exact `"%macro%"`; inside other quotes a valid NTFS name with `&` would run commands. On Linux and macOS the same template is a known limitation of the POSIX quoting. |
| 2026-12-24 | The `%` cases of the cmd.exe round-trip test are checked only on `windows-2025` | Wine's cmd.exe handles `%` and carets differently from Windows'; Wine is the second device, Windows the reference. |
| 2026-12-25 | Windows recycle bin: `RecycleBinUnavailable` only when the shell says there is no bin; three layers against permanent deletion (size against the bin's limit first, the shell's question cancelled, the disk looked at afterwards); every loss is `ErrorDeletedPermanently` plus `logExtraError()` | Windows deletes what does not fit the bin permanently, even after announcing it as recyclable (found by the tests on windows-2025); the engine treats a missing item as success and retries, so only the extra log reaches the user in every case. |
| 2026-12-25 | Windows directory watcher is polled by `fetchChanges()` without a thread; a buffer overflow is an update of the watched folder; the folder's identity is checked once per second | Same model as the other platforms' watchers; Windows does not notify when the watched folder itself is renamed. |
| 2026-12-25 | Windows sockets use libidn2 for international host names, not Windows' own IDN functions; `WSAStartup()` once, no `WSACleanup()` | Windows' functions implement IDNA 2003; one behavior on all platforms. |
| 2026-12-25 | When one base folder is a local path on Windows or macOS, names on one side that differ only in case and have no exact partner on the other side become a conflict ("name is used by more than one item"), inactive, with their content; matched pairs stay matched; Linux and server-to-server pairs unchanged | Upstream's `matchFolders()` splits such a group again by exact case, so `Docs` and `docs` from a case-sensitive server were merged into one local folder without a conflict, the server was restructured on the next run, and versioning could lose one of two case-twins. A conflict is non-destructive. The volume's real case sensitivity is not queried, as decided on 2026-11-24. Not covered: both sides on servers with a versioning folder on a case-insensitive local drive (known issue). |
| 2026-12-25 | Item names from servers and archives that are path syntax on Windows are refused: one check on every folder listing in `AbstractFileSystem` (`\`, `/`, NUL, empty, `.`, `..`), and `:` wherever a native path is built from a foreign name | A server could list `..\..\x` and make a sync write or delete outside the chosen folder; `name::$DATA` reached a file's default stream and destroyed a saved version (confirmed on windows-2025). The items are reported as errors and left alone on both sides. Linux and macOS are unaffected (`\` and `:` are legal there). |
| 2026-12-25 | Windows engine choices: real shell icons (`SHGetFileInfoW`, `IShellItemImageFactory`), the default exclude filter and the hidden database file as in FreeFileSync 7.6 (the last release with Windows code), the lock file's session is the parent process ID, no portable mode | Upstream's current source has none of its Windows code; 7.6 is the reference where behavior had to be chosen. |
| 2026-12-25 | `.sync.ffs_db` stays byte-compatible between platforms; file IDs of another platform only cost move detection (copy and delete instead of move) | Fixed-width little-endian fields, no volume ID; tested with databases written on Linux and on Windows. |
| 2026-12-25 | Work stops after M4 step 4 until the weekly usage limit resets | Decided by the owner. |
| 2026-12-25 | Windows manifest: system DPI awareness, not per-monitor v2; long-path aware; no `activeCodePage` | `wx+/dc.h` reads the primary monitor's scale once, so per-monitor v2 would show wrong sizes on a second monitor with another scale; an `activeCodePage` of UTF-8 would turn the best-fit check of `escapeCommandArg()` off. |
| 2026-12-25 | `%csidl_...%` macros and `[volume name]` paths (in the manual, not in the published source) fail with a clear error on Windows in step 5a and are implemented in step 5b; two volumes of the same name are an error | Before, such a path created a folder literally named `%csidl_Desktop%` or `[Backup]`. FreeFileSync 7.6 took whichever drive answered first. |
| 2026-12-25 | External commands on Windows: what is guaranteed and what is best effort | Guaranteed and tested on windows-2025: a macro's value arrives as exactly one argument, byte for byte, at the program the user's template starts through cmd.exe, and never runs as a command at that level. Best effort only: refusing templates that hand a value to a program which evaluates its argument as code (shells, PowerShell `-Command`, script hosts, launchers). Three review rounds kept finding new spellings, so the list of known interpreters is a safety net, not a guarantee; a user who routes a name through an interpreter (`python -c`, `ssh host …`) owns that risk, and the manual says so with the safe alternatives. For comparison, FreeFileSync 7.6 (the last release with Windows code in the sources) replaced the macros as plain text, then expanded environment variables in the result (a file named `%PATH%.txt` was changed) and started the program directly without cmd.exe, so `&` in a name was harmless unless the user's own command called `cmd /c`; what later Windows releases do is not in the published sources (the manual's Windows examples with `start`, redirection and `& exit 0` need cmd.exe). |
| 2026-12-25 | Windows: startup errors show a message box only on a visible window station (also for batch starts); in an invisible session the apps exit with code 4 and leave a log file | A Task Scheduler job run "whether user is logged on or not" must never hang on a box nobody can see; a person double-clicking a broken batch file must still see why nothing happened. |
| 2026-12-25 | Windows: the theme is fixed at start (a change of the system's light/dark setting applies at the next start); folders and files are opened by shell item ID on a thread of their own, never by a bare path | wxMSW follows the system live but the grids' colors do not; a bare path lets the shell start `Photos.exe` for the folder `Photos` (confirmed on windows-2025), and the shell call can block on its own dialog. |
| 2026-12-27 | The repository requires approval for workflow runs from all external contributors (was: first-time contributors only) | Asked by the owner: the repository is public and the self-hosted Mac must never run fork code; the `runs-on` routing of fork pull requests to hosted runners only routes honest forks, the approval is the real barrier. Never approve a fork's run without reading its workflow changes. |
| 2026-12-27 | A `try/**` branch runs the macOS arm64 checks on the self-hosted Mac without a pull request (`mac-runner.yml`: push to `try/**` and manual runs only, never `pull_request`); `try/<task>-red` is expected to fail in a test step | Asked by the owner. |
| 2026-12-28 | Windows crash reporting (step 5c): the package ships `crashpad_handler.exe` but not `crashpad_wer.dll`, and sentry-native's screenshots are switched off | With the DLL beside the handler, sentry-native registers it in the user's registry, which a portable zip must not do; the price is that fast-fail crashes go unreported (heap corruption is still caught according to Crashpad's sources; neither case is tested yet, stage 4 adds both). Screenshots are on by default in sentry-native's Windows builds and would send screen content |

## Needed from the repository owner

- For the self-hosted Mac runner (a Mac mini, arm64, macOS 27.2, Xcode 27.2), before any build or test can run there:
  1. `brew install bash coreutils flock pkgconf make cmake` (optional: `ccache create-dmg`).
  2. Remove `SessionCreate` from `~/Library/LaunchAgents/actions.runner.*.plist` (or set it to false) and restart the runner service (`./svc.sh stop`, `./svc.sh start`): with it, jobs cannot open app windows.
  3. Free disk space: 10 to 12 GB are free, and the jobs refuse to start below 10 GB.
  4. Optional: Rosetta 2 (`softwareupdate --install-rosetta --agree-to-license`) so the x86_64 builds can be run, not only compiled.
  5. Delete the logs of the four workflow runs for commit `5b0e321` (macOS build, zen tests, sync tests, ZIP AFS test): their checkout step shows the Mac's login name. Later runs mask it.

- Since the Mac mini's runner was moved to `~/actions-runners/filesync` (between 2026-12-25 and 2026-12-27) its jobs have no window server session again (`svc.sh` installs the launch agent with `SessionCreate`), so the start check and the batch run fail in every macOS workflow: in `~/Library/LaunchAgents`, in the `actions.runner.*.plist` that belongs to cuong-tran-FreeFileSync (not the two other runners' files), delete the `SessionCreate` key or set it to false; then in `~/actions-runners/filesync` run `./svc.sh stop` and `./svc.sh start` while logged in to the desktop. Nothing has to be installed. The move also made the local library cache point to the old folder; that is fixed in `mac-runner.sh` (pull request pending).
- Public logs that showed the Mac mini's login name or an unsalted path hash: all deleted on 2026-12-27 with the owner's OK: the 62 runs listed in `mac-runner-log-audit-2026-12-27.md` (shared notes folder; 57 sync test runs since 2026-11-25, 3 runs of the runner's first day, the runs with the hash) and two found afterwards (52060101022, 52061085160); GitHub answers 404 for the run logs and job logs of all 64. `main` and `dev` have the fixes (#26, #27, #25). A branch without #26 that runs the macOS sync tests would add another. How to check: to read a log's content use `gh run view <run> --job <job> --log` the first time (`gh api …/jobs/<id>/logs` only returns a redirect, no content); to check that a log is gone from GitHub use `gh api -i repos/cuong-tran/FreeFileSync/actions/runs/<id>/logs` (404), because `gh run view --log` keeps local copies in `~/.cache/gh` and still shows deleted logs on the machine that fetched them (the owner's MacBook has such copies; they are not public).
- License texts in the packages (found 2026-12-27 while building the Windows zip): the Linux tar.gz/.deb and the Mac zip/DMG of this fork contain no license text at all (neither FreeFileSync's nor the linked libraries'); the Windows zip (a CI artifact only) ships upstream's `License.txt` unchanged, which opens with "private use only" terms for the official editions, and a `ThirdPartyLicenses.txt`. To decide before any package is given to others: whether a fork's build ships upstream's opening terms or only the GPL and library license parts, and that the Linux and macOS packages get license texts too (the GPL asks for a copy with every binary; several libraries ask for their notices). Nobody on the team is a lawyer.
- 2026-12-27 17:40 to about 19:44 UTC (over, cause unknown): on the Mac mini attaching and detaching disk images hangs (time limits of about 120 s; FAT, APFS and HFS+ alike; arm64 and x86_64), so every zen, sync and DMG job there crawls or fails. Diagnosed from the job logs by the macOS engineer: no cancelled job explains it (the only one cancelled inside an image test before that left 0 images, and 9 jobs passed after it); most likely macOS' own disk image or mount service is stuck. `hdiutil detach -force` failed in three clean-ups, so images are still attached (disk10, disk11), and a clean-up that runs out of time may not have restored the owner's app preferences. For the owner: look first (`hdiutil info`, `diskutil list`, the processes and the `diskarbitrationd` log as listed in the coordinator's message of that day), then stop the runner, restart the Mac, log in, start the runner; or set `MACOS_RUNNER=hosted`. Afterwards the stopped macOS jobs of [#30](https://github.com/cuong-tran/FreeFileSync/pull/30) are re-run. A follow-up for the scripts (time limits for `hdiutil` in clean-up and tests, preferences restored before the disk-image stage, a short image trial in setup) is proposed, not written. Update 19:55 UTC: the owner ran the diagnosis commands on the Mac mini and they worked normally; from 19:44 UTC jobs pass again, clean-up included, so the stuck image is gone. Whether the Mac was restarted is not known. The failed macOS jobs of #30 are being re-run.
- Resolved 2026-12-27: the Mac mini had under 10 GB free from about 13:00 UTC, so every macOS job that may build libraries stopped at setup (on #24, #28 and #29; none a code failure). The owner freed space; the stopped jobs were re-run. Library builds stop below 10 GB, so the Mac mini needs a margin above that.
- Repository secrets for Sentry (builds work without them, reporting stays off): `SENTRY_DSN`, `SENTRY_AUTH_TOKEN`, `SENTRY_ORG`, `SENTRY_PROJECT`.
- Later, for notarized Mac builds: an Apple Developer ID certificate and app-specific password.

## Upstream bugs found by the tests

Marked `KNOWN_ISSUE` in `Tests/zen`, not fixed (upstream code):

- `zen/sys_error.cpp` `formatGlibError()`: treats `G_FILE_ERROR` codes as errno values, so the message is wrong (e.g. `G_FILE_ERROR_NOENT` prints as `EINTR`).
- `zen/sys_info.cpp` `getUserDownloadsPath()`: throws instead of falling back to `~/Downloads` when `xdg-user-dir` is not installed (non-root users only).

## Open issues

- `Resources/Animal.dat` is not in the upstream source zip, so every build from these sources (the Linux packages included) shows "Failed to load image" on first start, when the welcome dialog opens. Found by the new start check. CI uses a placeholder image for now. To do in M3 packaging: ship an own image in its place (decided over copying it from the official binaries, whose artwork license is unclear).
- FreeFileSync sometimes does not end on SIGTERM (about 1 in 50 in the test loop): upstream's signal handler is not async-signal-safe and the main thread can block in it. Present before the Sentry work. Since #23 the Sentry test stops the apps with SIGKILL only (the start checks still use SIGTERM with a fallback to SIGKILL after 10 s); upstream's handler is left alone.
- ThreadSanitizer reports a data race in `Zbase`'s default constructor (`zen/string_base.h`, upstream code; it looks like the terminator written to a shared empty string). Seen by the third reviewer of #30 on the Mac with the volume lookup threads; not examined yet, not caused by that pull request.
- `main`'s Linux build was red from 2026-12-24 (the Sentry test, fixed on `dev` by #20 and #23) until [#31](https://github.com/cuong-tran/FreeFileSync/pull/31) brought both fixes to `main` (squash `6b7cce59`, 2026-12-28 local time, owner's OK; `main` merged back into `dev` as `68e1f899`). [#29](https://github.com/cuong-tran/FreeFileSync/pull/29) (the runner cache fix for `main`) is updated from `main` (`444bb21f`), green since 2026-12-28 (21 checks passed, 1 skipped) and needs the owner's OK.
- Not exercised yet, because the repository secrets are missing: a real upload to Sentry and `sentry-cli debug-files upload`.
- Untested on macOS: shut down and sleep, the "no recycle bin on this volume" mapping, socket code.
- Natural sort of 100,000 mixed names takes about 3.5 s on macOS arm64 versus 1.8 s on Linux (normalization per comparison); accepted for now.
- GitHub's macOS arm64 runners are short of capacity: jobs wait 10 minutes or more, and some are cancelled as "not acquired by Runner". A re-run fixes it.
- Network file systems (FTP, SFTP, Google Drive) are only compiled on macOS, not run.
- `afs/gdrive.cpp` (upstream): the OAuth login loop never closes the accepted client socket. Left as is.
- The Mac UI has only been seen through CI screenshots. To check on a real Mac: main window layout (fonts and sizes were set for GTK), dark mode, Dock icon, tray item, the application menu, opening files from Finder, drag and drop, folder picker, sounds, "Show in Finder". Dock progress (`wx+/taskbar_mac.cpp`, `dock_tile_mac.mm`) is implemented but has never been seen. Not testable in CI: Finder opens, the modal-dialog guards, starting a batch process from a running app. The app icon is upscaled from a 128 px image.
- Crash capture for x86_64 is tested on a real Intel runner only on manual dispatch (`sentry_dry_run`); under Rosetta 2 on the arm64 runners Crashpad catches no crashes, so those scenarios are skipped there with a printed reason.
- FreeFileSync can crash by itself when it gets SIGTERM right after starting (seen on hosted macOS runners as "Illegal instruction" or "Killed"): upstream's SIGTERM handler is not async-signal-safe. This was the cause of the flaky Sentry scenarios (a second dump from that crash, not a duplicate upload); the Sentry test stops the apps with SIGKILL only (#23, after the same crash left a dump of its own in `c-setting-RealTimeSync` on 2026-12-25; the keyboard-driven scripts of (h) and (o) on Linux still stop with SIGTERM and without a time limit). The crash itself is open; its exact frame was never captured.
- On macOS 27, a file named `._X` beside `X` on an APFS side cannot be mirrored to FAT/exFAT by a downloaded (provenance-tracked) FreeFileSync: macOS keeps `X`'s attributes under that name there. It fails or shows as a difference on each run; the exclude filter `*/._*` is the remedy.
- Fixed by PR #14 (2026-11-26), from `docs/MAC_TEST_REPORT.md` (F1 and F12 came to `main` first with the self-hosted runner work): Xcode 27 build (F1), RealTimeSync under App Translocation (F2), Gatekeeper steps in the README (F3), blank wrapped text in message boxes including the crash-report notice (F4), live light/dark switch (F5), Edit menu (F6), macOS default filter (F7), Windows/Linux texts (F8), libidn2 download fallback (F12), start check screenshots, modal windows and preferences (F15), Sentry release name (F17). Checked by the owner on their Mac (macOS 27.2) with the branch's build from a quarantined DMG: F2 (RealTimeSync opened through Open Anyway finds `/Applications/FreeFileSync.app`); F6 with a real keyboard (Cmd+V in the versioning folder box, Cmd+A/Cmd+C in the file grid and on an error popup); F5 with a real system appearance switch; Options > Color theme applied at once. Still to check: Cmd+V in a password prompt shown during a comparison; Cmd+C/Cmd+A in the overview tree and the configuration list; the result dialog right after a sync, focus on Close, Cmd+A then Cmd+C copies the whole log (the forwarding sends wxEVT_CHAR_HOOK first, which the log panel handles); Cmd+V in the versioning folder box with a non-Latin input source (e.g. Russian), and with an empty clipboard Cmd+V there does nothing (no click on "Versioning"); dialogs open during a switch keep their colors until reopened (not handled).
- Fixed by PR #17 (merged 2026-11-30): F4 assert, F9, F10, F11 (bars), F13, F16, F18 (names). F14 is upstream behavior (a language switch marks the configuration as saved, same on Linux) and is left alone. Still for a person to check on a Mac (they need a key window, which the injected probe cannot get without taking the owner's keyboard): Cmd+V in a password prompt during a comparison; Cmd+A/Cmd+C in the overview tree and the configuration list; result dialog after a sync, Cmd+A then Cmd+C copies the log; Cmd+V in the versioning folder box with a Russian input source and with an empty clipboard; VoiceOver with the new button names and a big log; menus in a few languages, Cmd+?, F-keys with fn, Control+Tab swaps sides, the new tooltips; the new icon in Dock, Finder and the DMG window; the DMG on macOS 13 to 15.
- The file grids, overview and logs are custom-drawn and expose no rows to VoiceOver (about 2 to 3 days to make `zen::Grid` accessible). The slow accessibility tree of big logs (F18) did not reproduce (20,100 items, under 0.01 s).
- The dSYM path for the Mac apps is exercised by the dry run, but a real upload to Sentry has never happened (no secrets).
- The DMGs (`FreeFileSync-14.13-macos-<arch>.dmg`, about 19 MB, both apps plus an Applications link) have no background picture; their window layout has only been checked by the script, not by eye.
- The Linux "Sentry build" job fails on every branch since 2026-12-24. Cause found (test and release engineer, screenshot and window list of run 51561433021): upstream released FreeFileSync 14.14 on 2026-12-15, the `o-options` scenarios' settings had no `LastOnlineCheck`, so the app checked for updates at start and its "14.14 is available" dialog sat over the main window and took the test's keys. Designed app behavior; the runner image change was a coincidence. Fix on [#20](https://github.com/cuong-tran/FreeFileSync/pull/20) (`linux-sentry-test` into `dev`, commits `86f0ac7`, `90ade20`): every settings file the test writes records a recent update check, and failures keep a screenshot, window tree and stderr; merged 2026-12-24; #18 and #19 were merged with this check red. Since the fix no Linux scenario of `Tests/sentry/run.sh` starts with the settings file missing altogether (macOS (f) still does). `Tests/sync/main.cpp` `--write-global` lacks `LastOnlineVersion` the same way (harmless there; to add in M4 step 4).
- Upstream 14.14 (2026-12-15) is not imported yet: the monthly workflow last ran on 2026-12-02. Import it with the `ffs-upstream-update` skill or wait for the run of 2027-01-01; merging `upstream` into `main` is the owner's call.
- Windows, from the reviews of step 2: names with unpaired UTF-16 surrogates cannot be used (listed with U+FFFD, operations throw); `escapeCommandArg()` refuses names with `"` or its best-fit look-alikes; Wine's cmd.exe expands `%` differently, so those cases of the escaping test count only on `windows-2025`. Not covered by the escaping: batch files that use `"%~1"`, `set` or `cmd /c … %*`, unquoted `%~1`, delayed expansion inside the batch file.
- `FreeFileSync/Source/Makefile` (fork's rule from #7) recompiled every object on every run with clang, because each object depended on its `.d` file, written just after it; fixed in #19 (merged 2026-12-24).
- Windows recycle bin: refusing to delete items that do not fit the bin relies on blocking the shell's confirmation dialog, proven only on Windows Server 2025 (the only real Windows in CI). Untested: Windows 10 and 11, FAT/exFAT/ReFS and removable volumes, third-party network shares. To check by a person on such machines before a Windows release. Paths of 260 or more characters cannot be recycled (error, the item stays).
- Windows directory watcher: while a folder is watched (RealTimeSync), its parent folders cannot be renamed, and "safely remove" for its drive is probably refused (untested).
- Untested on Windows: a real shutdown or sleep (only the privilege handling is tested), `SetSuspendState` on Modern Standby devices.
- Windows, from step 3: known limits: an item whose own path has 260 or more characters cannot be recycled (error, the item stays); the limit is unknown for redirected folders and removable drives without bin settings (then only the cancelled question and the look afterwards protect the item), and an inner redirected folder without settings gets the outer one's limit (a false "too large" is possible); measuring a large folder cannot be cancelled (needs a callback in the AFS interface); a loss may be in the log twice. Wine 9 has no recycle bin through `IFileOperation` and watches only the folder itself, so those tests count only on windows-2025. Not tested: unstable file IDs, local volumes without a GUID path.
- Upstream finding (Windows engineer, not tried): `zen/stream_buffer.h` does not compile with `assert()` enabled, because `isLocked()` is defined nowhere, so `BUILD=debug` should fail on Linux too.
- Known issue, macOS and Windows: with two case-sensitive servers and a versioning folder on a local drive that ignores case, deleting or overwriting both `A.txt` and `a.txt` in one sync keeps only one version, without an error (the case-twin rule applies only when one base folder is local).
- Windows engine, not tested: FTP, SFTP and Google Drive against a real server (also on Linux and macOS), a Google Drive sign-in on Windows (firewall), SMB shares that hold names with `:`, ReFS and file systems without file IDs, two computers competing for a lock file, the removal of an unfinished lock file. Missing by design for now: ACLs, owners, alternate data streams, Volume Shadow Copy, portable mode (not in upstream's current source).
- A refused `:` name during a sync goes through automatic retry (delay only). Deleting a Google Drive folder is one call, so an unsafe child name goes with its parent.
- GUI (upstream): when only conflicts remain after a comparison, the main window says "No files to synchronize" and marks the configuration as in sync, for every kind of conflict. Left as upstream has it (2026-12-25): the conflict rows are visible in the grid and batch jobs warn.

## Review findings

### M1 step 1 (`d1e9037^..128099a`, `/code-review medium`)

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | `Tests/zen/run.sh` drops the caller's `CXXFLAGS` and has no glib 2.76 cap; fails to compile with glib 2.78+ | important | fixed in `584a353` (also in `Tests/zip_afs/run.sh`) |
| 2 | `Tests/zen/run.sh` can miss a failed compile job and link stale objects | important | fixed in `584a353` |
| 3 | Running `zen_test` directly uses the real recycle bin (sandbox only in `run.sh`) | important | fixed in `50448c1`: those tests are skipped without `ZEN_TEST_SANDBOX` |
| 4 | `test_paths.cpp` dereferences an empty optional when `HOME` is unset | important | fixed in `50448c1` |
| 5 | `zen/build_info.h` `#error` on platforms other than Linux, macOS, Windows | important | no change needed: kept on purpose; the message now names the supported platforms (`90c338a`) |
| 6 | Timeout test leaves a `sleep 10` process behind | nit | fixed in `c22d105` |
| 7 | A `KNOWN_ISSUE` that no longer reproduces does not fail the run | nit | fixed in `50448c1` |
| 8 | Test helpers lack the `//throw FileError` comment | nit | fixed in `c22d105` |

### M1 step 2 (`9a0f61e^..8f3c1fd`, `/code-review medium`)

Result of the step: both apps compile, link and start with clang 20 + libc++ on Linux. Two source fixes (`#include <exception>` in `zen/scope_guard.h`, an `int64_t` cast in `application.cpp`), three clang-only `-Wno-` flags for style warnings in upstream code. The g++ command lines are byte-identical to before.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | Object folder is shared between g++ and `STDLIB=libc++` builds, so switching toolchains fails at link | important | fixed in `f36f54a`: non-default toolchains get their own binary name and object folder (e.g. `FreeFileSync_x86_64-clang-libc++`) |
| 2 | Compiler family detection matches "clang" anywhere in `--version` and treats everything else as GCC | nit | fixed in `f36f54a`, `62e5860`: detection from `__clang__`/`__GNUC__` |
| 3 | CI start check passes when the app shows an error dialog | nit | fixed in `8b96471` and follow-ups: new `.github/build/check-app-starts.sh` (window title, error popups, stderr) |
| 4 | Cache key of the clang job misses the inline wxWidgets flags | nit | fixed in `8b96471` |
| 5 | Stale docs (job count, g++-only wording) | nit | fixed in `bbfdcb8` |
| 6 | g++ test entries run as root, clang entries as a normal user | nit | no change needed: both variants are useful coverage; a comment is added |

### M1 step 3 (`8f3c1fd..5ef2d42`, `/code-review medium`)

Result of the step: `.github/workflows/macos-build.yml` builds and caches the libraries for arm64 and x86_64 (cold about 10 to 12 minutes per architecture, cached about 1 minute). Work list for M3 step 1 from the compile probe: 17 of 21 `zen/*.cpp` stop at `#include <glib.h>` in `zen/sys_error.h`; `file_path.cpp` needs `environ`, `legacy_compiler.cpp` a floating-point `from_chars` fallback (Apple's needs macOS 26), `thread.cpp` a replacement for `sys/prctl.h`.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | `package.sh` does not know the toolchain-suffixed binary names | important | fixed in `93c562e`: shared `toolchain_suffix()` in `common.sh`; default package names unchanged |
| 2 | Compiler detection in `build-free-file-sync.sh` can fail randomly (SIGPIPE under `pipefail`) | important | fixed in `93c562e`, `e939de1`; all M1 scripts and workflows audited for the same pattern |
| 3 | `otool | awk ... exit` can abort a local macOS library build silently | important | fixed in `93c562e`, `e939de1` |
| 4 | Start check does not report the exit code of an app that dies after showing its window | nit | fixed in `147bdfd` |
| 5 | Start check can time out when run as root with saved settings | nit | fixed in `147bdfd`: as root, the app runs as `nobody` |
| 6 | Hard-coded Xcode 26.3 path in the macOS workflow | nit | fixed in `e939de1`: newest installed Xcode 26.x is selected at run time |
| 7 | `CLAUDE.md` describes the old compiler detection | nit | fixed in `c28f8f2` |

### M2 step 1 (`cf27254^..304f86f`, `/code-review medium`)

Result of the step: `zen/crash_report.h` with a sentry-native and an empty implementation; `make FFS_SENTRY=1 SENTRY_DSN=...`; the DSN goes through a generated header, never a command line. The default build gains one empty object file and contains no Sentry code. Size with Sentry: about +0.9 MB per app plus a 1.3 MB `crashpad_handler`. sentry-native also builds for both macOS targets in CI.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | Consent is given unconditionally at start, so every Sentry build uploads without asking | important | fixed in `7c0f9bc`: consent follows the stored answer; none yet means reports are kept, not sent |
| 2 | Concurrent instances share one database folder and reset each other's consent state | important | fixed in `7c0f9bc`: the consent file is no longer deleted; verified in the sentry-native and Crashpad sources that processes lock their own run folder and reports |
| 3 | Resetting consent before init probably discards reports stored by an earlier run | important | fixed in `7c0f9bc`: reports are kept until consent is known, then sent or deleted; covered by a test |
| 4 | Reports are not flushed on exits through `terminateProcess()` | important | fixed in `7c0f9bc` with `std::at_quick_exit`, no edit to upstream files |
| 5 | A non-Sentry build deletes the crash handler a Sentry binary of another toolchain needs | important | fixed in `c48509d` |
| 6 | `FFS_TEST_CRASH` can crash release builds on start | important | fixed in `7c0f9bc`: only while reporting is active and the environment is not `release` |
| 7 | Sentry uses libcurl outside FreeFileSync's curl init/cleanup order | important | fixed in `07ce91b`: shutdown before `teardownAfs()`; curl's global init is reference-counted, so the init order is safe |
| 8 | Confusing build error when the pkg-config file has no handler path | nit | fixed in `51829b2` |
| 9 | `make clean` fails or leaves files behind for Sentry builds | nit | fixed in `51829b2` |
| 10 | `crash_report_init.h` relies on transitive includes | nit | fixed in `7c0f9bc` |

### M2 step 2 (`304f86f..51829b2`, `/code-review medium`)

Result of the step: `zen/crash_scrub.*` removes paths, URLs, user and host names from report texts; setting `<CrashReports Enabled=.../>` in `GlobalSettings.xml`, a checkbox in the options dialog and a first-start notice; `Tests/sentry/run.sh` crashes the apps against a fake Sentry endpoint in nine scenarios; a "Sentry build" CI job; packages are built with Sentry and debug files uploaded only when the secrets exist. Minidumps contain module paths and stack memory, which cannot be scrubbed on the client; the README says so.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | OK in the options dialog stores consent "on" for a user who never saw the notice | important | fixed in `48bf917`: the checkbox starts unticked without an answer and is stored only when the user changes it; covered by a test |
| 2 | Scrubber leaks paths after an unmatched quote or containing an apostrophe | important | fixed in `c2b91b5`: quotes are boundaries, unterminated quoted paths are scrubbed to the end of the line, linear time; adversarial and 10^6-character tests added |
| 3 | The "no Sentry code in default builds" check can pass a binary full of it (SIGPIPE under `pipefail`) | important | fixed in `2083164`; CI now proves the check fails on a Sentry binary |
| 4 | RealTimeSync keeps sending after the user opts out in FreeFileSync | important | fixed in `48bf917`: both apps watch `GlobalSettings.xml` (every 5 s) and apply a changed answer; covered by a test |
| 5 | The "Default" button turns reporting back on after an opt-out | important | fixed in `48bf917` |
| 6 | A second process can re-apply an old consent value while the GUI holds an unsaved change | important | fixed in `48bf917`: the answer is written to `GlobalSettings.xml` at once; a process without an answer withholds its own reports and leaves the shared state alone; two-process test added |
| 7 | `make clean FFS_SENTRY=1` for one app removes the crash handler of the other | nit | fixed in `b80eb4e` |
| 8 | `make clean all FFS_SENTRY=1` builds without the Sentry makefile part | nit | fixed in `b80eb4e` |
| 9 | `FFS_SENTRY=0` skips the stale-handler cleanup | nit | fixed in `b80eb4e` |

### M3 step 1 (`a0b5c3f..50065e4`, `/code-review medium`)

Result of the step: all of `zen/` compiles on macOS with Apple clang, warning-free, for arm64 and x86_64; `Tests/zen` passes on both (x86_64 under Rosetta) in about a minute per job. The Linux command lines are unchanged. Directory watcher and recycle bin were marked "not ported yet" for this step only.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | Copying permissions can leave a read-only target writable (`copyfile(COPYFILE_ACL)` after `chmod`) | important | fixed in `8f7308a` and a follow-up: ACLs are copied with `acl_get_file`/`acl_set_file` before owner and mode (symlinks through a descriptor); tested with read-only files, folders and symlinks as non-root |
| 2 | A file copy fails entirely when its extended attributes cannot be copied | important | fixed in `8f7308a`: an extended-attribute error never fails or discards a copy; unexpected errors go to the sync log. Tested against a FAT disk image; the logging branch could not be provoked |
| 3 | Opening a file for reading fails where read-ahead cannot be set | important | fixed in `f8d316a` |
| 4 | A new socket can leak into a child process started by another thread | important | fixed in `511d95a`: one `lockFdInheritance()` guard for `consoleExecute` and socket creation; other descriptor sites audited |
| 5 | A failed sleep request can be reported as success | nit | fixed in `f8d316a` |
| 6 | Natural sort and path comparison allocate on every non-ASCII comparison | nit | fixed in `5a7a838`, `292907c`: case mapping through a table built once, normalization skipped where not needed. 100k mixed names: natural sort 3.5 s on macOS arm64 versus 1.8 s on Linux |
| 7 | `Tests/zen/run.sh` accepts bash 4.3 but needs 4.4 | nit | fixed in `4a14e9e` |
| 8 | A deployment-target change does not re-run the zen tests | nit | fixed in `4a14e9e` |

### M3 step 2 (`50065e4..292907c`, `/code-review medium`)

Result of the step: FSEvents directory watcher (`zen/dir_watcher_mac.cpp`), recycle bin through `NSFileManager` (`zen/recycler_mac.mm`), shut down and sleep; every `Tests/zen` test runs on macOS arm64 and x86_64 (38 cases, 1750 checks), the watcher test 20 times in a row.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | Copying extended attributes to FAT/exFAT/SMB creates visible `._name` sidecar files | important | fixed: extended attributes are copied only to volumes that store them natively; on the FAT test image no `._*` files appear |
| 2 | Ejecting a disk mounted inside the watched folder is reported as the watched folder being unavailable | important | fixed: only an unmount at or above the watched folder reports it unavailable. The runner showed FSEvents sends nothing when the watched folder's own volume is force-detached, so `fetchChanges()` also checks once per second that the folder exists (`4dcb578`) |
| 3 | Watcher drops all events when the watched path and the on-disk path differ in Unicode form | important | fixed: paths are compared component by component; tested with NFC/NFD and different-case spellings |
| 4 | ACL copy fails on volumes that reject ACL calls with anything but `ENOTSUP`, even with no ACL to copy | important | fixed: nothing is written when neither side has explicit entries; volumes without ACL support are skipped |
| 5 | ACL copy removes entries the target inherited from its folder | important | fixed: the new ACL is the source's explicit entries followed by the target's inherited ones; tested with an inheritable entry on the parent |
| 6 | Folder attribute copy throws when the folder cannot be opened for reading | nit | fixed: never throws on macOS; unreadable folders are skipped, other errors logged |
| 7 | Modified files can be reported as created (FSEvents accumulates flags) | nit | fixed: the watcher remembers paths already reported as created; exactly one `create` per new file in the test |
| 8 | An empty trash path is returned silently after a successful move | nit | fixed: falls back to the URL's path; documented in `recycler.h` |

### M3 step 3 (`b4b35bb..3289e88`, `/code-review medium`)

Result of the step: `make engine` builds `libffs_engine.a` (everything but the UI) on Linux and macOS through the new `FreeFileSync/Source/platform.mk`; `Tests/sync` runs real comparisons and synchronizations headlessly (19 cases on Linux, 22 on macOS) in the new `sync-tests.yml`; the ZIP test runs on macOS; `crash_report_sentry.cpp` compiles on macOS. The engine needs no wx initialization. Files outside the UI that still compile against wx: `config.*`, `localization.*`, `icon_buffer.*`, `base_tools.cpp`, the icon loader, `afs/native.cpp` (inventory in `CONTRIBUTING.md`).

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | Google Drive login on macOS holds the process-wide descriptor lock across a blocking `accept()` | important | fixed in `f3e2601`: the listening socket is non-blocking, so the lock is never held across a wait; other users of the lock audited |
| 2 | Icon loading can crash on a file name that is not valid UTF-8 (nil path into AppKit) | important | fixed in `081a69e`: nil paths and Objective-C exceptions become errors; tested with a real invalid-UTF-8 name on the FAT image |
| 3 | The macOS recycle bin sync test looks only in `~/.Trash` and can leave items in a real trash | important | fixed in `deff9b5`: both possible trash locations are checked and always cleaned up |
| 4 | `sync-tests.yml` does not run for UI and `wx+` headers the engine includes | nit | fixed in `bd9f1bf` |
| 5 | `afs/ftp.cpp` platform branches have no `#else`, so Windows would compile functions without a return | nit | fixed in `42df8c0`: `#else #error` added to every platform branch that must produce a value |
| 6 | `Tests/zip_afs/run.sh` needs bash 4.4 on macOS but does not check | nit | fixed in `bd9f1bf` |
| 7 | The makefiles stop on hosts other than Linux and macOS | nit | no change needed: intended, like the `#error` in `zen/build_info.h` |

### M3 step 4 (`bd9f1bf..1152282`, `/code-review medium`)

Result of the step: `FreeFileSync.app` and `RealTimeSync.app` build for arm64 and x86_64 in `macos-build.yml`, ad-hoc signed and linked against system libraries only; they start on the runner and show a window, and FreeFileSync runs a mirror job in batch mode. Artifacts: `FreeFileSync-14.13-macos-<arch>.zip` and screenshots. Known defect at the end of the step: buttons with icon and text draw their text twice on macOS.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | The attempted fix for doubled button text clears the label, so Compare and Synchronize lose their text after the first refresh | important | fixed in `81b5a8f`: wxOSX's `SetFont()` re-applies the stored label as the native button title; the two button classes now hide the label only during `SetFont()`. Screenshots show each text once, also after a refresh |
| 2 | A config opened from Finder replaces the configuration underneath an open modal dialog | important | fixed in `d3d229c`: Finder opens are queued while a dialog is open or an operation runs, and loaded afterwards |
| 3 | Quit, Preferences and About from the application menu are not blocked while a modal dialog is open (Cmd+Q can destroy the main window under it) | important | fixed in `d3d229c`: ignored with a beep while a modal dialog is open, in both apps |
| 4 | Double-clicking a `.ffs_batch` while the app runs loads it instead of running it | important | fixed in `d3d229c`: a new process of the app runs the job; failures show an error dialog |
| 5 | Files passed by Finder at launch skip the checks command-line arguments get | nit | fixed in `d3d229c`, `b3f0612` |
| 6 | The start check can pass for an app that only shows an error popup | nit | fixed in `fb2797e`: expected window title required; error windows, early exits and crash reports fail the check |
| 7 | The bundle makefile rule misses inputs (own image, deployment target, crash handler) | nit | fixed in `b3f0612` |
| 8 | `mac_bundle.sh` and its recipes break with spaces in paths | nit | fixed in `b3f0612` |
| 9 | The Mac build posts unexpected values to upstream's update server | nit | fixed in `d84514f`: no update check on macOS; the menu item shows a notice pointing to this repository's releases |

### M3 step 5 (`83f890e..bf0ef72`, `/code-review medium`)

Result of the step: a `DMG` job wraps both apps into `FreeFileSync-<version>-macos-<arch>.dmg` with `.github/build/wrap-mac-dmg.sh` (create-dmg, signatures verified inside the mounted image); the Mac apps build with `FFS_SENTRY=1` with `crashpad_handler` in each bundle, and `Tests/sentry/run.sh` runs on macOS.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | macOS keeps crash dumps made while reporting is off; a later "send" could upload them (two test scenarios red) | important | fixed in `06a16f9`, `e4c17e5`: a revoked-period marker in the report database; all reports are deleted at start with "don't send" and before "send" applies again; new scenario `c-revoked-then-send` |
| 2 | The build path for shipped Mac apps with the real Sentry secret has never run | important | fixed in `be9d11c`, `838a356`: `workflow_dispatch` input `sentry_dry_run` runs the same path with a fake DSN; the first dry run exposed two breakages, both fixed |
| 3 | Sentry Mac executables ship their debug map with build paths | nit | fixed in `be9d11c`: executables are stripped after `dsymutil` and re-signed; UUIDs match and `sentry-cli` reports them usable |
| 4 | `wrap-mac-dmg.sh` force-detaches a same-named volume the user may have open | nit | fixed in `73ba448`: the script stops with a message instead |
| 5 | Crash capture for x86_64 is never tested (skipped under Rosetta) | nit | fixed in `be9d11c`, `8420f50`: a "Sentry tests (Intel)" job on `macos-15-intel` (on dispatch); every scenario passes there, crash capture included |
| 6 | `Tests/sentry/run.sh` accepts bash older than 4.4 on macOS | nit | fixed in `e4c17e5` |
| 7 | The "sentry-native not found" message gives Linux advice on macOS | nit | fixed in `94b5392` |

### Self-hosted macOS runner (`79879b9..074c8df`, `/code-review medium`)

Result so far: the macOS jobs of all four workflows choose the owner's Mac for pushes, manual runs and same-repository pull requests, and `macos-15` for fork pull requests, with `MACOS_RUNNER=hosted` or the `hosted` input; `.github/build/mac-runner.sh` checks tools without installing, masks private names, keeps a local cache and cleans up; screenshots are window-only there. Nothing has been built on the Mac yet (tools missing, no window session).

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | The toolchain report can be uploaded unscrubbed when its step fails | important | fixed in `3375ed1`: scrubbing is its own `if: always()` step before every upload |
| 2 | Window screenshots from the Mac can show the owner's login and are uploaded | important | fixed in `c3c6a65`, `3375ed1`: no screenshots at all off GitHub's runners |
| 3 | Cleanup misses leftover apps that were started by relative path | important | fixed in `53af6bf`, `3375ed1`: matched by resolved executable; apps start by absolute path; verified on the Mac |
| 4 | Crash-report filter misses reports when the bundle path contains a symlink | important | fixed: both path spellings are matched |
| 5 | Title and error-popup checks may silently turn off on hosted runners | important | fixed: decided from the window list; hosted logs show "window titles: readable" |
| 6 | Disk-image cleanup silently does nothing without a usable python3 | important | fixed: `PlistBuddy`; an unreadable list is a warning |
| 7 | The local cache is never trimmed when the work folder path contains a blank | nit | fixed; self-test uses a path with blanks |
| 8 | The trash cleanup's path check can be bypassed with `..` | nit | fixed: strict validation with 23 hostile and benign self-test cases |
| 9 | The diagnostics job skips setup/cleanup and prints FileVault, SIP and admin status | nit | fixed: manual runs only, with setup and cleanup; the security-posture lines are gone |

### Self-hosted macOS runner, second round (`074c8df..0b6138c`, `/code-review medium`)

Result: everything builds and passes on the owner's Mac (macOS 27.2, Xcode 27.2; about 27 minutes for all four workflows, one job after another) and on GitHub's runners. Fixed on the way: F1 and F12 of the Mac test report, build-machine paths in the libraries and apps (`check-binaries` is now an error), `mktemp -d` ignoring `TMPDIR` on macOS 27, and the AppleDouble companions on FAT/exFAT (`e9ee443`). The kernel renames and removes a companion with its item, so the engine only has to hide it from listings.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | A second `mac-runner.sh cleanup` in a job fails, so the diagnostics workflow ends red and skips cleanup stages | important | fixed in `3a44fa9`: eight independent stages, no dependence on `TMPDIR`, self-tested twice. Also found: a failed preferences read made cleanup delete the owner's real preferences domain; fixed |
| 2 | Any `._X` next to `X` is hidden on FAT/exFAT/network volumes, also an ordinary user file of that name | important | fixed in `c07e4e8`: only regular files with the AppleDouble header are hidden (about 14 µs per candidate); new test on FAT and exFAT |
| 3 | A failed local cache restore is reported as a hit | important | fixed in `3a44fa9`: a failed restore removes the partial folder and reports a miss |
| 4 | The diagnostics FAT probe mounts an image outside the runner's temp folder | nit | fixed in `c0518e9`: probes removed; DMGs on the Mac are built with `hdiutil` inside the work folder (create-dmg mounted under `/Volumes`) |
| 5 | The start check can pass on hosted runners without testing the window title | nit | fixed in `b240e6d` |
| 6 | `check-binaries` can report a binary clean when the home path contains special characters | nit | fixed in `3a44fa9` |
| 7 | Usage text omits `self-test` | nit | fixed |

### M4 step 1 (`7b09b27..21fdca3`, Opus reviewer, high effort)

Result of the step: `FFS_TARGET=win-x86_64` builds all libraries on Linux from a cold cache in about 7 minutes (warm: 1.5); `windows-check.exe` passes under Wine 9.0, on `windows-2025` and in CrossOver. The zen probe at `7b9ca8f`: 3 compile, 22 fail; first `zen/i18n.h:99` (`std::abs` without `<cstdlib>`), then shared by all `zen/build_info.h:34` (BuildArch on LLP64); own errors in `file_access`, `file_traverser` (`lstat`), `file_io` (`st_blksize`), `sys_error` (errno names), `thread`, `zstring` (GLib); missing `langinfo.h`, `sys/wait.h`, `sys/resource.h`, `ifaddrs.h`, `sys/socket.h`; ten files fail only in headers, mostly `zen/time.h` (`gmtime_r`, `localtime_r`, `timegm`), also `serialize.h` (`sysconf`, `posix_memalign`) and `guid.h`. Default `_WIN32_WINNT` is Windows 7; step 2 sets 0x0A00.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | The static-link check (`objdump \| grep -q` under `pipefail`) can pass with a forbidden DLL import | important | fixed in `3220dc5` (also `macro_value`) |
| 2 | The zen probe includes `*_mac.*` and can never reach 0 failures | nit | fixed in `3220dc5` |
| 3 | Every file's first error is the forced `zen/i18n.h` include | nit | fixed in `3220dc5`, `352bb9e` |
| 4 | "Roots stay current with Windows Update" overstated for `--enable-ca-native` | nit | fixed in `09e758d`; `cacert.pem` requirement added to the plan's step 5 |
| 5 | Empty `DEPS` array under `set -u` on bash before 4.4 | nit | fixed in `6d45fdc` |
| 6 | A macro without value prints blank | nit | fixed in `3220dc5` |
| 7 | `CLAUDE.md` lacks the Windows build | nit | fixed by the coordinator on `dev` |
| 8 | Second review: the `<cstdlib>` pre-include hides `i18n.h`'s missing include from the probe | important | fixed in `31c93c2`: `i18n.h` is a counted entry of its own, pre-include only while it fails |
| 9 | Second review: header errors shared by all files hide each file's next error | nit | fixed in `31c93c2`, `7b9ca8f` |
| 10 | Second review: the DLL check is a deny-list | nit | fixed in `31c93c2`: allow-list |
| 11 | Second review: empty `TARGET_OPTIONS` in `build-sentry-native.sh` under `set -u` | nit | fixed in `b27d23a` |

### Remaining Mac test findings ([#17](https://github.com/cuong-tran/FreeFileSync/pull/17), `9d3dab8..6fd877b`, Opus reviewer, high effort)

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | `wrap-mac-dmg.sh` forced detach ejects by a mount path that no longer resolves, so images stay attached silently | important | fixed in `a33f1fa`: device resolved first, failures reported; HFS+ kept |
| 2 | Compare and Synchronize named after their tooltip, not their label | nit | fixed in `248310b` |
| 3 | `make-mac-icon.mm` relies on transitive includes | nit | fixed in `08cbaa8` |
| 4 | Second msgid "&Send crash reports" | nit | kept: the label needs the mnemonic for the assert |
| 5 | Tooltips show F5/Ctrl+N on macOS | nit | fixed in `248310b`: Mac notation |
| 6 | Stale catalog after switching back to English fixed only on macOS | pre_existing | kept: Linux stays as upstream wrote it |
| 7 | Second review: the disk to eject is not checked to be a disk image | nit | fixed in `56a34d4` |
| 8 | Second review: an attached but unmounted image is not found | nit | fixed in `56a34d4` |
| 9 | Second review: "(F11)" hint on macOS | nit | fixed in `6fd877b`: dropped |

### M4 step 2 (`dev..0d463a7`, Opus reviewer, high effort)

Result of the step at `0d463a7`: every core `zen/` file compiles for Windows (probe 29 compile, 0 fail); `Tests/zen` on windows-2025 34 cases, 1673 checks, 0 failures; under Wine 9.0 1622 checks, 0 failures, 7 parts skipped (Wine lacks `CreateSymbolicLinkW`, background priority mode, case-only renames on its host file system); directory watcher and recycle bin are counted `NOT_PORTED_YET_TEST_CASE` on Windows. In CrossOver on the owner's Mac the traverser's NFC/NFD test fails because the bottle lives on APFS, which merges the two spellings (not a zen issue).

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | `escapeCommandArg` escapes `"` as `\"`, which cmd.exe ignores: a remote file name with `"` in an "Open with" command runs arbitrary commands; `%VAR%` in paths is expanded | important | fixed in `9c3b835`, `e739b37` (cmd.exe-safe quoting, `%` as `^%`, caret form for arguments with `"`), round-trip test with 37 hostile arguments (`58ca7d5`..`ab30a6e`); second review pending |
| 2 | New Windows behavior untested on windows-2025 (read-only delete, attribute copy, junctions, `toWinApiPath`, escaping) | important | fixed by `ab30a6e`; second review pending |
| 3 | Partial copy left read-only when closing fails | nit | fixed by `ab30a6e`; second review pending |
| 4 | `timetToNativeFileTime` overflows and wraps; 1601-01-01 becomes FILETIME 0 ("unchanged") | nit | fixed by `ab30a6e`; second review pending |
| 5 | `shutdown.cpp` falls into the Linux `systemctl` branch on Windows | nit | fixed by `ab30a6e`; second review pending |
| 6 | Inheritable handles of `consoleExecute` leak into concurrent `CreateProcess` calls | nit | fixed by `ab30a6e`; second review pending |
| 7 | Replacing a read-only file fails on Windows | nit | fixed by `ab30a6e`; second review pending |
| 8 | `wineLacks()` calls Win32 in test code | nit | fixed by `ab30a6e`; second review pending |
| 9 | Second review: arguments containing `"` still inject or are altered: `%NAME:search=replace%` expands despite the carets (`%CMDCMDLINE:x=%` yields a live `&`), and a `.cmd`/`.bat` target parses the argument a second time | important | fixed at `d10e44d`: `escapeCommandArg()` rejects any argument containing `"` with an error on Windows; the caret form is removed; third review found no argument without `"` that runs a command, for an `.exe` or a `.cmd` forwarding `%*` (windows-2025: 41 cases, 2028 checks) |
| 10 | Second review: a macro inside a larger quoted string of a user's template (`tool "--file=%item_path%"`) breaks out of the quotes with a valid NTFS name like `a&calc&.txt`; `main_dlg.cpp` strips quotes only around an exact `"%macro%"` | important, UI code | for M4 step 5: Windows refuses a macro inside an open quote; also `consoleExecute(ffsLaunchPath)` at `main_dlg.cpp:6438` is unescaped |
| 11 | Second review: the round-trip test has no `%NAME:a=b%` arguments and no `.cmd` target | nit | fixed at `d10e44d` |
| 12 | Second review: the retry-and-restore branch of replacing a read-only target and the time clamp are untested; two stale comments | nit | fixed at `d10e44d` |
| 13 | Third review: `%change_path%` in RealTimeSync's command line is never escaped (`RealTimeSync/tray_menu.cpp`), and the manual recommends that use on Windows: a watched file named `a&calc&.txt` would run a command | important, upstream UI code | for M4 step 5 (in the plan) |
| 14 | Third review: the new `SysError` of `escapeCommandArg()` is not caught by its UI callers | important, UI code | for M4 step 5 (in the plan) |
| 15 | Third review: characters that Windows' best-fit tables turn into `"` (U+FF02 and others) can split an argument for ANSI programs | important as a gap | fixed in `8553695`, `97faf89`: such arguments are refused; with the check off, windows-2025 split `x＂ ＂--option` in two |
| 16 | Third review: `CALL` target tested only with `&`; length limit tested only for the `.exe`; comment omits ZIP as a source of `"` | nit | fixed in `8553695`, `97faf89`; no `call` case injects on windows-2025 |
| 17 | Fourth review: local names can be refused too (U+2033 `″`, U+FF02 `＂`, on code page 874 also U+201E), and `replaceMacro` escapes all eight macros even when the template uses one | nit, UI code | for M4 step 5 (in the plan) |
| 18 | Fourth review: `CP_ACP` is this process's code page; an `activeCodePage` UTF-8 manifest would silently turn the best-fit check off | nit, latent | for M4 step 5 (in the plan) |

### M4 step 3 ([#21](https://github.com/cuong-tran/FreeFileSync/pull/21), Opus reviewer, high effort)

Result of the step so far: `zen/dir_watcher_win.cpp` (`ReadDirectoryChangesW`), `zen/recycler_win.cpp` (`IFileOperation`, one STA thread per call), shutdown and sleep, Winsock in `zen/socket.h`, international host names in the Windows libcurl build; no not-ported test is left on Windows. Found by the engineer's own tests on windows-2025 and fixed before the PR: Windows deletes a file larger than the recycle bin permanently although it announced it as recyclable (now refused with an error, the file stays), and reports an oversized folder in a way that looked like "recycle bin unavailable" (now an error too).

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | The check for "deleted permanently" cannot fire after a cancelled or blocked operation: the item's existence is never checked, so on a Windows version that treats the blocked dialog as consent an oversized file would be destroyed while the user is told it was not deleted | important | partly fixed in `7bf7e8d` (size check before the shell is involved, the shell's question cancelled, result judged by the trash path and the disk); the rest is findings 8 to 10 |
| 2 | The progress sink is destroyed before the `IFileOperation` that references it | important, latent | fixed in `66ca16f` |
| 3 | Shares with unstable file IDs fail every deletion with a misleading error instead of "recycle bin unavailable" | nit | fixed in `df23da0` |
| 4 | `std::thread` can throw `std::system_error` past the documented error types | nit | fixed in `51fe3cb` |
| 5 | Watcher comment wrong about parents: a watched folder's parents cannot be renamed | nit | fixed in `4933f9e` |
| 6 | Recycle bin tests lack symlinks, long children of a short folder, a child in use | nit | fixed in `c87e7f8` |
| 7 | Tests don't check that a free drive letter was found | nit | fixed in `b4f7900` |
| 8 | Second review: "deleted permanently" is thrown as a plain `FileError`, which both `moveToRecycleBinIfExists` wrappers in `afs/abstract.cpp` swallow when the item is gone, so the user is never told | important | fixed in `3dc34b3`: a distinct error (`ErrorDeletedPermanently`) that both wrappers rethrow; tested through the real sync engine, with a mutation run that fails without the fix; rare remaining paths are finding 15 |
| 9 | Second review: the size check runs before it is known whether the volume has a recycle bin: on removable drives a large file gets "too large" on every sync instead of "recycle bin unavailable" | important | fixed in `cd6598f`: the shell says inside `PreDeleteItem` of the real operation whether the item would be recycled, then the size is checked |
| 10 | Second review: when the volume cannot be resolved the size check is skipped silently; redirected known folders on a share have a bin whose limit (`BitBucket\KnownFolder`) is never read | important | fixed in `186f9a7`: the known folder's own limit is read; an unknown limit is named in the code and rests on the cancelled question and the look at the disk |
| 11 | Second review: a capacity of 0 refuses everything, even empty files | nit | fixed in `cd6598f`: a limit of 0 gives "recycle bin unavailable" |
| 12 | Second review: `RecycleBinSize` policy, the default capacity and `NoRecycleFiles` are untested | nit | fixed in `ab7d99e`: measured and tested on virtual disks of 8 MB, 100 MB and 60 GB; Windows ignores the `RecycleBinSize` policy |
| 13 | Second review: measuring a huge tree doesn't stop at the limit and can't be cancelled | nit | fixed in `28b555e`: stops at the limit; no cancel hook |
| 14 | Second review: "it was not deleted" checks only the path, not the file's identity | nit | fixed in `59b372a`: file IDs compared where they are stable |
| 15 | Third review: a permanent deletion can still end without an error when the look at the disk itself fails, when only parts of a folder were destroyed (a retry recycles the rest), when the sync is cancelled during the retry countdown, or because the shell's cancel is trusted before the disk is looked at | important, low probability | fixed in `197607e`: every detected loss (item gone, parts of a folder gone, outcome unknown) goes to `logExtraError()` where it is detected; tested on Windows and through the sync engine |
| 16 | Third review: remembered "deleted permanently" paths go stale; nested redirected folders take the first matching limit, not the deepest; the virtual-disk tests don't restore state on every path; FAT may reuse file IDs | nit | fixed in `197607e`, `da18398`, `ff5df37` (the innermost folder's limit applies, as measured for the shell) |
| 17 | Fourth review: a drive that vanished during the operation is reported as "deleted permanently" | important (false alarm) | fixed in `50ba847`: "not known what happened"; tested by detaching the virtual disk between the operation and the lookup |
| 18 | Fourth review: an already cancelled operation reports a loss instead of its cause; the message blames the shell for another program's deletion; the nested-folder test passes with the old code | nit | fixed in `50ba847`, `f90adba` (the test seen failing with the old code) |
| 19 | Fifth review: when the shell was told to cancel and the lookup throws, nothing is logged, so a loss is hidden if the item vanished anyway; for links, the lookup needs list permission on the parent and can log a false "not known" | nit, optional | open: follow-up in step 4 |

### M4 step 4 ([#22](https://github.com/cuong-tran/FreeFileSync/pull/22), Opus reviewer, high effort)

Result of the step so far: `make TARGET_OS=win engine` cross-builds the engine; `Tests/sync` and `Tests/zip_afs` run under Wine and on windows-2025; databases written on Linux and on Windows are read on both. Found by the engineer and fixed before the PR: a server or archive can list a name such as `..\..\x`, which is a path on Windows, so a sync could have written or deleted outside the chosen folder; every folder listing now passes one check in `AbstractFileSystem` (names with `\`, `/`, NUL, empty, `.`, `..` are refused as errors; names with `:` cannot be created on a local drive).

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | `:` is refused only on creation: versioning deletes through an unchecked path, so a server item `report.txt::$DATA` destroys the just-saved version `report.txt` (NTFS default stream) | important, security | fixed at `f9a270c`: `:` is refused in `getNativePath()` for every operation on a path built from foreign names; confirmed on windows-2025 that the old code destroys the saved versions (run 51685609650) and the fix prevents it |
| 2 | Folders that differ only in case on a case-sensitive side (`Docs`, `docs`) are merged into one folder on Windows without a conflict; a later two-way sync then deletes one of them on the server | important, engine logic | partly fixed at `f9a270c` (the conflict rule of 2026-12-25; eight engine tests through a case-sensitive in-memory file system on all six test platforms); the rest is finding 9 |
| 3 | A failed lock file write leaves a partial `sync.ffs_lock` (handle opened without `DELETE` access) | nit | fixed at `f9a270c` |
| 4 | Google Drive sign-in socket binds all interfaces | nit, inherited | fixed at `f9a270c`: loopback only |
| 5 | Refused names go through automatic retry | nit | fixed at `f9a270c` for names refused at listing; a refused `:` during the sync is still retried (delay only) |
| 6 | "Verify copied files" skips the flush for read-only files | nit | fixed at `f9a270c` |
| 7 | The hostile-names test never goes through `compare()`/`synchronize()`; the PR text claims too much for Google Drive | nit | fixed at `f9a270c` |
| 8 | Two accidental edits to upstream lines in `afs/ftp.cpp`, `afs/sftp.cpp` | nit | fixed at `f9a270c` |
| 9 | Second review: case-twin conflicts are inactive rows, so the "unresolved conflicts" warning never lists them and a batch run skips them silently (after `b.txt` is renamed to `a.txt` next to `A.txt` on the server, the local `b.txt` is deleted with no warning) | important | fixed in `2799fed`: the twin row itself is active and listed in the warning, one line per twin; tests check the warning text and unchanged sides |
| 10 | Second review: twins of different types (file `A.txt`, symlink `a.txt`) are not detected; with versioning the saved file can be lost | nit, rare | fixed in `2799fed`: twins are detected across files, symlinks and folders |
| 11 | Second review: a comment claims the two-servers-with-local-versioning case is covered; test gaps (two exact pairs side by side, Unicode plus case twins) | nit | fixed in `2799fed` |
| 12 | Third review: a mirror or custom pair with nothing else to do is skipped before conflicts are collected, so the twin warning never appears there | important | fixed in `3a9dffc`: conflicts are collected before the skip when one side is a local folder on Windows or macOS (all conflict kinds; see Paused for the owner's decision) |
| 13 | Third review: include, time and size filters deactivate folder twins again | important | fixed in `3a9dffc`: a twin folder is reported as long as something in it matches the filter |
| 14 | Third review: a matched pair differing in case can be renamed on the server onto a symlink or folder of that name | nit | fixed in `3a9dffc`: a conflict |
| 15 | Third review: twins raise the conflict count, so a first sync can get the "significantly different" warning falsely | nit | open |
| 16 | Fourth review: no blocker. Nits: comment at `synchronization.cpp:2576` should name all conflict kinds; no test for a non-twin conflict in an in-sync custom job; the rename test checks no warning text; `endFilterClashingFolders()` is linear per folder; the GUI (upstream) says "No files to synchronize" when only conflicts remain | nit | open: follow-up in step 5 |

### M4 step 5a ([#24](https://github.com/cuong-tran/FreeFileSync/pull/24), two Opus reviewers in parallel, high effort)

Result of the step so far: `FreeFileSync_x64.exe` and `RealTimeSync_x64.exe` link on Linux with llvm-mingw (icon, version info, manifest; imports only Windows system DLLs), start on windows-2025 and close cleanly; a batch mirror job passes; screenshots are artifacts of the Windows build run (`windows-apps-screenshots-windows`, `-wine`). External command templates are expanded in one pass on Windows with each value as one escaped argument; the apps start programs without cmd.exe. Linux and macOS: `make -n -B` identical (verified by the reviewer), sources unchanged.

| # | Finding | Severity | Outcome |
|---|---|---|---|
| A1 | `openWithDefaultApp()` gives the shell a bare folder path: with `Photos` and `Photos.exe` side by side a double-click can start the exe | important, security | fixed at `a2df520`: opened by item ID; reproduced on windows-2025 (by path both `Photos.exe` and `report.exe` started, by item ID neither) |
| A2 | RealTimeSync's raw `%change_path%` reaches cmd.exe through the inherited environment and FreeFileSync's post-sync command | important, security | fixed at `a2df520`: post-sync and external commands go through the single-pass expansion; tested through the real chain with `a&md INJECTED&.txt`; scripts are told to use delayed expansion |
| A3 | `cmd /c %item_path%` (and `powershell -Command`) reparse the name: still injectable | important, security | partly fixed at `a2df520`; see finding C1 |
| A4 | Adjacent quoted pieces corrupt the argument (`"a b""c d"`) | nit | fixed at `a2df520` |
| A5 | Removing the user's quotes breaks `if "%change_action%"=="delete"` | nit | fixed at `a2df520` |
| A6 | Startup errors are lost when RealTimeSync starts FreeFileSync through a hidden cmd.exe | nit | fixed at `a2df520` |
| A7 | `%csidl_…%` is refused in path phrases but not in commands; two manual lines still recommend it | nit | fixed at `a2df520` |
| A8 | "Show in file manager" settings of an official install or of another platform are not mapped | nit | fixed at `a2df520`; near-default variants are finding C4 |
| A9 | Design: a server file opened with the default application runs from `%TEMP%` without Mark of the Web | hardening | fixed at `a2df520`: `Zone.Identifier` on temp copies; FAT skipped |
| B1 | Taskbar progress goes to a child panel or an owned dialog, so only batch mode shows it | important | fixed at `a2df520`: the owner chain is followed to the top window |
| B2 | An unattended run (Task Scheduler, no visible session) can hang on a message box for a startup error | important | partly fixed at `a2df520` (a box only on a visible window station, else exit code 4 and a log file); see finding C2 |
| B3 | Switching Windows between light and dark while the app runs mixes the colors (the live handling is macOS only) | important | fixed at `a2df520`: the theme is fixed at start |
| B4 | Minimizing the sync dialog does not minimize the main window | important | fixed at `a2df520` |
| B5 | No `SetErrorMode(SEM_FAILCRITICALERRORS)` at startup | nit | fixed at `a2df520` |
| B6 | "Dark" is offered below build 18362, where every start logs an error that fails batch exit codes | nit | fixed at `a2df520` by code; no older Windows build tested |
| B7 | Large icons can come out tiny (`SHIL_JUMBO` without a 256 px version) | nit | fixed at `a2df520` |
| B8 | `private LDFLAGS :=` is expanded before `crash_report.mk` is included: the Sentry libraries would be missing from the Windows link (step 5b) | nit | fixed at `a2df520` |
| B9 | Wine skips of the app checks are not counted | nit | fixed at `a2df520` |
| C1 | Second review: the inner-shell check is a position-sensitive deny-list; `powershell -Command (Get-Item %item_path%).Length`, a `-File` cmdlet parameter, a parenthesized `for /f`, `@cmd /c` and others are accepted | important, security | partly fixed in `3c75853` (a re-parsing program anywhere in the template refuses it; `for` refused entirely); the rest is finding D1 |
| C2 | Second review: RealTimeSync can still hang in an invisible session with a readable but incomplete `.ffs_real` | nit | fixed in `2539099` |
| C3 | Second review: opening a ZIP base folder always fails now | nit, regression | fixed in `841561f`: the archive opens by item ID |
| C4 | Second review: near-default "open" commands (`start "" "%local_path%"`) still resolve a folder by path | nit | fixed in `841561f` |
| C5 | Second review: the minimize test doesn't restore through the main window's taskbar button | nit | fixed in `04e11a3`: restoring the main window brings the dialog back, the app needed no change |
| D1 | Third review (the reviewer compiled the check and ran about 100 templates): accepted are a quoted interpreter path with forward slashes and a blank, a word starting with `/` taken for an option (`mintty /bin/bash -lc`), `powershell/c -File`, variables only cmd.exe knows (`%CMDCMDLINE%`, `%__APPDIR__%`, `%x:~1,20%`), and `start "" %local_paths%` with several items | important, security | fixed in `e9c866b`: the reviewer's harness refuses every listed template (and all 128 of the test's refused list) and accepts the manual's examples, the defaults and the near-misses; sync tests on windows-2025 1,814 checks |
| D2 | Third review: nits: the run-time command isn't mapped until restart; RealTimeSync reports a refused template only at the first change; an error from the shell after 2 s is lost; opening several items can block 2 s each | nit | fixed in `e9c866b` except the two limits of the shell thread (an error after 2 s is lost, several items can block 2 s each) |
| E1 | Fourth review (narrow check of `e9c866b`): no blocker. Nits: `getProgramName()` strips only `.exe`/`.com` (`pwsh-preview.cmd -c …` accepted); folder names in `/` paths cause false refusals (the manual's own PowerShell `-File` alternative written with forward slashes; `robocopy %local_path% D:\env /mir`); `MANUAL.md` should limit "unchanged" to programs with usual argument parsing and mention the refused `%VAR:…%`, `%CMDCMDLINE%`, `%__APPDIR__%`; the invisible-session errors no longer name the config file; `start "" /D` at a drive root is tested only as text | nit | open: first commit of step 5b |

### M4 step 5b ([#30](https://github.com/cuong-tran/FreeFileSync/pull/30), Opus reviewer, high effort)

First review at `e32410d1` (2026-12-27): 2 important findings, 9 nits; the full text with the coordinator's decision per item is in the notes folder (`m4-step5b-review1.md`).

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | `0417f04e` made the refusal of interpreters depend on the position in the command and on the parent folder: `if exist C:\x C:\Windows\System32\WindowsPowerShell\v1.0\powershell -Command Remove-Item %item_path%` is accepted (a regression from `dev`; the one-argument guarantee is not affected) | important | fixed in `43d49554` (the three templates are refused and tested; exempt only `env`, `fish`, `debian` and other distribution names as an argument of an ordinary program); second review: closed, odd spellings left (12) |
| 2 | A drive that does not answer within 10 s is left out of the volume list, so `[Backup]\mirror` can resolve to the wrong one of two volumes of that name | important | fixed in `0121b6e5` for a drive that hangs, times out or gives an unclear error; second review: partly closed (13) |
| 3 | The volume query runs on the GUI thread for every folder field and keystroke, and once a second in RealTimeSync: a hanging drive freezes the window | nit | fixed in `2cfe27f7`: an ordinary path asks only its own drive (at most 500 ms), one running query per drive, RealTimeSync resolves on a worker thread |
| 4 | A misspelled `%csidl_...%` macro in a command reaches cmd.exe as text | nit | fixed in `2cfe27f7` |
| 5 | `windowsSafelyRemove` waits longer than the removal time limit, so it cannot fail on a missing notification | nit | fixed in `2cfe27f7` (15 s against 20 s) |
| 6 | RealTimeSync still looks at the watched folder every second during a removal request | nit | fixed in `2cfe27f7`: RealTimeSync does not touch a drive during a removal request; the watcher still reports the folder unavailable |
| 7 | Launcher: if its own path cannot be read, the exe is looked up relative to the current directory | nit | fixed in `2cfe27f7` (error, exit code 4) |
| 8 | The dropdown offers `?:\[Backup]\folder` as an alias for an unresolved path | nit | fixed in `2cfe27f7` |
| 9 | `check-windows-apps.sh` may remove its folders while the launcher still runs | nit | fixed in `2cfe27f7` |
| 10 | `package-windows.sh` checks only five resources | nit | fixed in `2cfe27f7` (compared with `git ls-files`) |
| 11 | `launcher.cpp` includes `windows.h` itself | nit | accepted (no app code, built with `winTargetFlags`); noted in `CLAUDE.md` |
| 12 | Second review at `2cfe27f7`: spellings still accepted: `"C:/tools/cmd"/c type %item_path%` (forward slashes, option right after the closing quote; `dev` refused it), `@` as a word of its own before an exempted name, a command inside quotes after `&`, a colon in the name | nit | fixed in `128d85a2` (the first three; the colon left); third review: closed for the reported forms, rarer ones left (15) |
| 13 | Second review: a drive that is re-enumerated or plugged in while the volumes are queried is never asked, so `[Backup]\mirror` still resolves to the other volume of that name; the test accepts it | important | fixed in `161fe2e4`: the drive list is read again after each round, new drives are asked within the same 10 s, `GetDriveTypeW` runs under the time limit; third review: partly closed (16); the new tests fail on the old code |
| 14 | Second review: the manual's `D:\backup\ssh\` breaks inside quotation marks; folder names with blanks like `My SSH Client` are refused; a drive whose `QueryDosDeviceW` fails is left out silently | nit | fixed in `128d85a2`, `161fe2e4`; third review: closed |
| 15 | Third review (narrow) at `039483ed`: partly quoted forward-slash spellings that `dev` refuses are accepted (`"C:/tools/"cmd/v:on/c type %item_path%`); `tool.exe "cd x&&C:\t\env tool" %item_path%` is accepted; new false refusals for folder names like `D:\Backup (ssh)` | nit | fixed in `6206d851` (also `@`, quote and backtick after an operator; known gaps listed in the comment of `command_template_win.cpp`); the coordinator read the tests: every listed spelling is in the refused set, the false refusals are pinned and in the manual |
| 16 | Third review: a drive that goes away during the lookup is only noticed if its letter stays free; if another disk takes the letter, `[Backup]` resolves to the other volume of that name, and the test expects it | important | fixed in `245a503a` (letter and device compared); fourth review: the reported cases are closed, another route is left (18) |
| 17 | Third review: `getVolumeName()` waits 500 ms on every call for a hanging drive instead of once (10 s for 20 folder fields) | nit | fixed in `245a503a`; fourth review: closed (503 ms once, then 0) |
| 18 | Fourth review (of `245a503a`): the name is read by drive letter while the answer is stored for the device; a disk replaced before the read gives its name to the old device, and `[Backup]` resolves to the wrong drive (run with the real functions on stubs); the test's fake drive hides it | important | fixed in `5e4625ea` by a redesign: a volume is identified by its volume GUID path and its name read only through it; the lookup runs twice and counts only if both passes agree. Fifth review: closed (the reviewer's model: 6,480 single events, 436,462 pairs, 1.66 million random lookups, no wrong letter; the tests fail on the previous commit). Volume names stay in step 5b |
| 19 | Fourth review: the error for an unresolved path does a new lookup and can say "is now: E:\ Please try again" for the drive that may be the wrong one; a drive can be listed twice as unknown | nit | fixed in `5e4625ea`; fifth review: closed |
| 20 | Fifth review (of `5e4625ea`): a card swapped behind an unchanged volume GUID during the second pass, while another drive stalls, is not noticed; "not ready" from a fixed disk counts as an empty drive, so the other volume of that name is taken | important (low probability; neither is the earlier race) | fixed in `13832d74`: the second pass is a confirmation (all volumes again, then the found one, then the drive list); "not ready" means "empty" only for removable and CD drives. Sixth review: both closed (a card swapped at every call of the lookup never resolves; 6,720 single events, 872,872 pairs, 626,000 random lookups without a wrong letter) |
| 21 | Fifth review: the Wine sync tests fail on `5e4625ea` (Wine cannot read a name through the device path; the path stays unresolved, the safe side); no test shows that read on real Windows | important (red check) | fixed in `13832d74`: a counted Wine skip; on windows-2025 the name read through the device path equals the one read through the GUID. Sixth review: closed |
| 22 | Fifth review: no test needs the second pass or the serial number; network drives of other redirectors may block all volume names; a disk without a GUID for a moment is read by device number; a volume of that name without a drive letter is ignored; error code 0 after a failed call; the new texts lack `_()` | nit | fixed in `13832d74`; sixth review: closed, each new check has a test that fails without it |
| 23 | Sixth review (of `13832d74`): a lettered drive that gives no answer within the 0.5 s of the confirmation pass is skipped, so a second "Backup" stick that said "not ready" first and is slow then goes unnoticed (new in this commit; a test asserts it) | important | fixed in `55426fb6`: such a drive is a doubt ("The drive %x does not answer."), the test that accepted a slow drive is turned round, a new test fails on `13832d74`. Diff read by the coordinator, no further review round. Consequence: a drive that regularly needs more than 0.5 s leaves volume names unresolved (the safe side) |
| 24 | Sixth review: the last read of the found volume may wait up to 10 s; no test needs the comparison of the other drives in the confirmation pass | nit | fixed in `55426fb6` (the last read has the limit of 0.5 s; a test where F: goes from empty to "Backup" fails without the comparison). `e89933b2` is a test-only fix: `windowsOpenItem` waited 10 s for a program start that took longer once on windows-2025 |

For the owner's list of checks on hardware: "Eject" in File Explorer for a real USB stick with a watched folder. Whether a disk that is spinning up can answer "not ready" (which counts as "no volume"). Paths by volume name on a PC with an empty card reader, and as a normal user (CI runs as administrator).

### M4 step 5c ([#32](https://github.com/cuong-tran/FreeFileSync/pull/32), Opus reviewer, high effort)

First review at `a20b14ef` (2026-12-29); the full text with the coordinator's decision per item is in the notes folder (`m4-step5c-review1.md`).

| # | Finding | Severity | Outcome |
|---|---|---|---|
| 1 | On Windows, Crashpad writes the environment block, command line, current directory and window title of the process into every minidump (user name, computer name, any secret in the environment, the batch file's path), against the README and the first-start notice; `check_report.py` never looks into the dump. Read in the sources, no dump examined | important | with the Windows engineer: a test that finds it in a real dump first, then a patch of Crashpad in `build-sentry-native.sh`, then the texts |
| 2 | `Tests/sentry/run-windows.sh` checks only `GITHUB_ACTIONS`, which the self-hosted Mac sets too; it deletes FreeFileSync settings in the Wine prefix and kills every process matching `_x64\.exe` (reproduced up to the guard) | important | with the Windows engineer: `RUNNER_ENVIRONMENT = github-hosted`, only its own processes |
| 3 | `check-windows-apps.sh` deletes `CrashReports` in the real `%APPDATA%` with a Sentry package, without a guard | nit | with the Windows engineer |
| 4 | `zen/crash_scrub.cpp` (shared): a user name with a blank leaks its second word; `\Users\Jane\x`, `\??\C:\Users\John` and `\Device\HarddiskVolume3\Users\jane\x` are not scrubbed. Latent: no app code calls `reportInternalError()` or `addCrashBreadcrumb()` yet | nit | with the Windows engineer, tests on all platforms |
| 5 | `CONTRIBUTING.md` says everything but fast-fail is caught; stack overflow is neither tested nor named | nit | with the Windows engineer |
| 6 | The settings watch in `crash_report_init.h` reaches Win32 without `toWinApiPath()`: with a path over 260 characters the process never follows "don't send" | nit | with the Windows engineer |
| 7 | `report_ok` in `run-windows.sh` searches `C:\Users` in raw JSON, where it can never match | nit | with the Windows engineer |
| 8 | `CLAUDE.md` on the branch still says there is no crash reporting for Windows | nit | the coordinator writes it on `dev` after the merge |
| 9 | In `windows-build.yml` the app checks of the default package need the `sentry` job | nit | with the Windows engineer (fix if simple) |

