#!/usr/bin/env python3
# Tests check_minidump.py with small hand-made dumps laid out as Crashpad writes them on Windows, Linux and macOS (python3 standard library
# only; all texts are made up). Tests/sentry/run.sh runs it before it relies on the checker.   check_minidump_selftest.py
import os
import struct
import subprocess
import sys
import tempfile

CHECKER = os.path.join(os.path.dirname(os.path.abspath(__file__)), "check_minidump.py")
MAIN, OTHER, HEAP = 0x7ffc00001000, 0x7f0000002000, 0x5500000000  # addresses: the stacks of two threads, other memory
USER, HOST = "janedoe", "janes-pc.local"
VALUE, FOLDER = "private-value-1f2e3d", "private-folder-1f2e3d"
SECRETS = (USER, HOST, "janes-pc", VALUE, FOLDER, "neighbour")  # must never be printed for Linux and macOS
failures = []


def utf16(text): return text.encode("utf-16-le")


def make_dump(platform_id, threads, memory, module="/opt/apps/FreeFileSync", process_id=77, extra=b"", registers=b""):
    """threads: [(ID, TEB, address, bytes of the stack)], memory: [(address, bytes)] besides the stacks"""
    streams = 3 if platform_id is None else 5
    blobs, offset = [], 32 + 12 * streams

    def add(blob):
        nonlocal offset
        blobs.append(blob)
        offset += len(blob)
        return offset - len(blob)

    name = add(struct.pack("<I", len(utf16(module))) + utf16(module) + b"\0\0")
    stacks = [(address, len(stack), add(stack)) for _, _, address, stack in threads]
    others = [(address, len(blob), add(blob)) for address, blob in memory]
    context = (len(registers), add(registers))
    thread_list = add(struct.pack("<I", len(threads)) + b"".join(
        struct.pack("<IIIIQQIIII", tid, 0, 0, 0, teb, *stack, *context) for (tid, teb, _, _), stack in zip(threads, stacks)))
    module_list = add(struct.pack("<IQIIII", 1, 0x400000, 1, 0, 0, name) + b"\0" * 84)
    memory_list = add(struct.pack("<I", len(stacks + others)) + b"".join(struct.pack("<QII", *m) for m in stacks + others))
    directory = [(3, thread_list), (4, module_list), (5, memory_list)]
    if platform_id is not None:
        directory.append((7, add(struct.pack("<HHHBBIIIIIHH", 9, 0, 0, 1, 1, 0, 0, 0, platform_id, 0, 0, 0) + b"\0" * 24)))
        directory.append((15, add(struct.pack("<III", 24, 1, process_id) + b"\0" * 12)))
    add(extra)
    return (struct.pack("<4sIIIIIQ", b"MDMP", 0, streams, 32, 0, 0, 0) + b"".join(struct.pack("<III", kind, 0, rva) for kind, rva in directory) +
            b"".join(blobs))


def main_stack(platform, frames, args, env, unset=False):
    """the main thread's stack from the stack pointer to its end: call frames, then what the kernel put there. returns (bytes, offset of the
    number of arguments, offset of the first string)"""
    # frames: a decoy (a small number, pointers further up, 0) and texts of a function's variables
    decoy = struct.pack("<8Q", 1, MAIN + 0x100, 0, 0, 5, 1, 0, 0)
    frames = (decoy + frames).ljust(1024, b"\1")
    own = [b"executable_path=/opt/apps/FreeFileSync", b"stack_guard=0x1"] if platform == "macos" else []
    auxv = [33, 0x7ffc11111000, 3, 0x400040, 9, 0x401000, 25, MAIN + 0x40, 0, 0] if platform == "linux" else []
    words = 1 + len(args) + 1 + len(env) + 1 + (1 if unset else 0) + (len(own) + 1 if own else 0) + len(auxv)
    strings, pointers = b"", []
    for text in [*args, *env, *own]:
        pointers.append(MAIN + len(frames) + 8 * words + len(strings))
        strings += text + b"\0"
    a, e = len(args), len(args) + len(env)
    block = [len(args), *pointers[:a], 0, *pointers[a:e], 0, *([0] if unset else []), *([*pointers[e:], 0] if own else []), *auxv]
    assert len(block) == words
    return frames + struct.pack(f"<{words}Q", *block) + strings + b"\0" * 8, len(frames), len(frames) + 8 * words


def run(dump, args, runner=None):
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "test.dmp")
        with open(path, "wb") as f:
            f.write(dump)
        env = {k: v for k, v in os.environ.items() if k != "RUNNER_ENVIRONMENT"}
        if runner:
            env["RUNNER_ENVIRONMENT"] = runner
        result = subprocess.run([sys.executable, "-I", "-X", "utf8", CHECKER, *[path if a == "DUMP" else a for a in args]], capture_output=True, text=True, env=env)
        return result.returncode, result.stdout + result.stderr


def expect(name, result, code, *texts, absent=()):
    problems = [f"exit code {result[0]}, not {code}"] if result[0] != code else []
    problems += [f"does not say {t!r}" for t in texts if t not in result[1]]
    problems += [f"says {t!r}" for t in absent if t.lower() in result[1].lower()]
    if problems:
        failures.append(name)
        print(f"FAILED: {name}: {'; '.join(problems)}\n{result[1]}")


#------------------------------------------------------------------------------------------------------------------------
OPTIONS = ["--user", USER, "--host", HOST, "--host", "janes-pc", "--marker", f"environment={VALUE}", "--marker", f"argument={FOLDER}",
           "--variable", "HOME", "--variable", "USER"]
ARGS = [b"/opt/apps/FreeFileSync", f"/tmp/{FOLDER}/neighbour.ffs_batch".encode()]
ENV = [b"XDG_CONFIG_HOME=/neighbour", f"HOME=/home/{USER}".encode(), f"USER={USER}".encode(), f"FFS_TEST_PRIVATE={VALUE}".encode(), f"NAME={HOST}".encode()]
IN_BLOCK = "is in the dump: arguments and environment, "

for platform, platform_id in (("linux", 0x8201), ("macos", 0x8101)):
    def check(name, code, *texts, main=None, other=b"nothing here", memory=(), cut=False, options=OPTIONS, damage=lambda d: d, **kwargs):
        stack, block, strings = main_stack(platform, main or b"", ARGS, ENV, unset=name.endswith("unsetenv"))
        if cut:  # what a fix may leave: the frames, and the frames with the pointers to the strings
            stack = stack[:block if cut == "block" else strings]
        # the main thread is not always the first one on Linux
        threads = [(77, 0, MAIN, stack), (78, 0, OTHER, other.ljust(512, b"\1"))]
        dump = make_dump(kwargs.pop("platform_id", platform_id), threads if platform == "macos" else threads[::-1], memory, **kwargs)
        for runner in ("self-hosted", "github-hosted"):  # never prints a text, not even on GitHub's machines
            expect(f"{platform}: {name}", run(damage(dump), ["--platform", platform, "DUMP", *options], runner), code, *texts, absent=SECRETS)

    whole = (f"marker 'environment' {IN_BLOCK}1x", f"marker 'argument' {IN_BLOCK}1x", f"variable HOME= {IN_BLOCK}1x", f"variable USER= {IN_BLOCK}1x",
             f"FAILED: user name {IN_BLOCK}2x", f"FAILED: host name {IN_BLOCK}1x", "with 2 arguments and 5 variables")
    check("arguments and environment", 1, *whole)
    check("arguments and environment after unsetenv", 1, *whole)
    check("frames only", 0, "none where it must not be", "not recognized", cut="block")
    check("frames and pointers", 0, "none where it must not be", cut="strings")
    path = f"/home/{USER}/.config/neighbour"
    for encoding in ("utf-8", "utf-16-le", "utf-32-le"):
        check(f"user name in a frame, {encoding}", 0, "note: user name is in the dump: stack in use, main thread, 1x", main=path.encode(encoding), cut="block")
        check(f"argument in a frame, {encoding}", 1, "FAILED: marker 'argument' is in the dump: stack in use, main thread, 1x",
              main=FOLDER.upper().encode(encoding), cut="block")
        check(f"variable in a frame, {encoding}", 1, "FAILED: variable HOME= is in the dump: stack in use, main thread, 1x",
              main="\1HOME=/neighbour".encode(encoding), cut="block")
        check(f"longer variable in a frame, {encoding}", 0, main="XDG_CONFIG_HOME=/neighbour".encode(encoding), cut="block")
    check("other thread", 1, "note: user name is in the dump: stack in use, other thread, 1x", "FAILED: marker 'environment' is in the dump: stack in use, other thread, 1x",
          other=f"{path} {VALUE}".encode(), cut="block")
    check("host name in a frame", 1, "FAILED: host name is in the dump: stack in use, main thread", main=HOST.encode(), cut="block")
    check("memory near a register", 1, "FAILED: user name is in the dump: memory near a register, 1x", "2 ranges besides the stacks",
          memory=[(HEAP, path.encode()), (HEAP + 4096, b"\2" * 512)], cut="block")
    check("memory near a register that points into the stack", 0, "note: user name is in the dump: stack in use, main thread, 1x", memory=[(MAIN + 64, path.encode())], cut="block")
    check("memory near a register that points to the environment", 1, f"marker 'environment' {IN_BLOCK}2x", memory=[(MAIN + 1024 + 256, VALUE.encode())])
    check("module name", 0, "note: user name is in the dump: module name, 1x", module=f"/home/{USER}/apps/FreeFileSync", cut="block")
    check("marker in a module name", 1, "FAILED: marker 'argument' is in the dump: module name, 1x", module=f"/{FOLDER}/FreeFileSync", cut="block")
    check("user name in registers", 0, "note: user name is in the dump: CPU registers, 1x", registers=f"/home/{USER}/.co".encode(), cut="block")
    check("marker in registers", 1, "FAILED: marker 'environment' is in the dump: CPU registers, 1x", registers=VALUE.encode(), cut="block")
    check("variable in registers", 1, "FAILED: variable HOME= is in the dump: CPU registers, 1x", registers=b"\0HOME=/neighbour", cut="block")
    check("host name in registers", 1, "FAILED: host name is in the dump: CPU registers", registers=HOST.encode(), cut="block")
    check("elsewhere", 1, "FAILED: marker 'environment' is in the dump: elsewhere, 1x", extra=VALUE.encode(), cut="block")

    # nothing that can't be checked may pass
    check("no dump", 1, "no minidump", damage=lambda d: b"<html>" + d)
    check("empty file", 1, "no minidump", damage=lambda d: b"")
    check("cut off", 1, "FAILED: the dump", damage=lambda d: d[:len(d) // 2])
    check("another platform", 1, f"no dump of {platform}", platform_id=2)
    check("no main thread" if platform == "linux" else "no stack", 1, "the main thread is not in the dump" if platform == "linux" else "the stack of the main thread is not in the dump",
          process_id=5, damage=lambda d: d if platform == "linux" else make_dump(platform_id, [(77, 0, MAIN, b"")], []))
    check("no memory list", 1, "no stream of type 5", damage=lambda d: d[:32 + 24] + struct.pack("<I", 99) + d[32 + 28:])
    check("no options", 1, "are needed", options=[])
    check("empty marker", 1, "empty or too short", options=[*OPTIONS, "--marker", "empty="])
    check("marker without a label", 1, "without a label", options=[*OPTIONS, "--marker", VALUE])
    check("wrong option", 1, "wrong arguments", options=[*OPTIONS, "--secret", VALUE])
    check("no user", 1, "are needed", options=OPTIONS[2:])
    check("no host", 1, "are needed", options=OPTIONS[:2] + OPTIONS[6:])
    check("empty user name", 1, "the user name is empty", options=["--user", "", *OPTIONS[2:]], cut="block")
    check("empty host name", 1, "the host name is empty", options=[*OPTIONS, "--host", ""], main=HOST.encode(), cut="block")
    check("short names", 0, "a user name is too short to be recognized", "a host name is too short to be recognized", options=["--user", "jd", "--host", "pc", *OPTIONS[6:]], cut="block")

    # letters outside of ASCII, which bytes.lower() leaves as they are
    for user, in_dump in (("J\u00d6RG", "J\u00d6RG"), ("J\u00d6RG", "j\u00f6rg"), ("j\u00f6rg", "J\u00d6RG"), ("J\u00f6rg", "Jo\u0308rg"), ("Jo\u0308rg", "J\u00f6rg")):
        for encoding in ("utf-8", "utf-16-le", "utf-32-le"):
            check(f"user name {user!r}, {in_dump!r} in the dump, {encoding}", 1, "FAILED: user name is in the dump: elsewhere, 1x",
                  options=["--user", user, *OPTIONS[2:]], extra=f"/home/{in_dump}/x".encode(encoding), cut="block")
expect("no file", run(b"", ["--platform", "linux", "/nonexistent/janedoe", *OPTIONS]), 1, "can't be read", absent=SECRETS)

# Windows: what run-windows.sh relies on
WINDOWS_TEXTS = ["jane", "PC-7", "USERNAME=", "HOME=", "private-value", "private job"]
for encode in (utf16, str.encode):
    for platform_id in (None, 2):
        for stack, process_data, code in (("/home/jane/.config", "", 0), ("x private job.ffs_batch", "", 1), ("on PC-7 now", "", 1), ("HOME=/home/jane", "", 1),
                                          ("private-value", "", 1), ("nothing", "C:\\Users\\jane", 1), ("nothing", "", 0)):
            dump = make_dump(platform_id, [(1, 0x7000, 0x1000, encode(stack))], [(0x7000, b"\1" * 40), (0x9000, encode(process_data) + b"zz")], module="D:\\apps\\a.exe")
            name = f"Windows: {stack!r}, {process_data!r}"
            expect(name, run(dump, ["DUMP", *WINDOWS_TEXTS], "github-hosted"), code)
            expect(name + ", self-hosted", run(dump, ["DUMP", *WINDOWS_TEXTS], "self-hosted"), code, absent=("jane", "PC-7", "private", "HOME"))
            expect(name + ", no runner", run(dump, ["DUMP", *WINDOWS_TEXTS]), code, absent=("jane", "PC-7", "private", "HOME"))
    for registers, code in (("C:\\Users\\jane\\", 0), ("private-value", 1), ("HOME=/x", 1), ("on PC-7", 1)):
        dump = make_dump(2, [(1, 0x7000, 0x1000, encode("nothing"))], [(0x7000, b"\1" * 40), (0x9000, b"zz")], module="D:\\apps\\a.exe", registers=encode(registers))
        expect(f"Windows: {registers!r} in registers", run(dump, ["DUMP", *WINDOWS_TEXTS], "github-hosted"), code, "is in the dump: CPU registers, 1x")
expect("Windows: empty text", run(make_dump(2, [(1, 0x7000, 0x1000, b"nothing")], [(0x7000, b"\1" * 40)]), ["DUMP", "jane", ""], "github-hosted"), 1, "an empty text")
for platform_id in (0x8101, 0x8201):
    dump = make_dump(platform_id, [(77, 0, MAIN, main_stack("linux", b"", ARGS, ENV)[0])], [])
    expect("Windows part, dump of another platform", run(dump, ["DUMP", USER, VALUE], "github-hosted"), 1, "no dump of Windows", absent=SECRETS)

print(f"check_minidump.py self-test: {f'{len(failures)} FAILED' if failures else 'all passed'}")
sys.exit(1 if failures else 0)
