# Patches for sentry-native's Crashpad

`build-sentry-native.sh` applies every `crashpad-<os>-<what>.patch` for the target's system (`linux` or `mac`) in sorted order, from the root of the unpacked sentry-native (`-p1`, paths like `a/external/crashpad/snapshot/...`), without fuzz. The build stops if one doesn't apply, if there is none for the target's system, or if there is any other file here but this one. They keep private data out of the crash dumps: port them to a new sentry-native, never build without them. The patch for Windows is inside the script. What each one does is in `CONTRIBUTING.md`, "What a dump may contain".

A changed, new or removed patch rebuilds the library, locally and in CI. `Tests/sentry/run.sh` checks the dumps.
