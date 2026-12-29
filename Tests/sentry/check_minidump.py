#!/usr/bin/env python3
# Looks for private texts in a crash dump (python3 standard library only). Used by Tests/sentry/run.sh (Linux, macOS) and run-windows.sh;
# tested with hand-made dumps by check_minidump_selftest.py.
#
# Windows:
#   check_minidump.py <minidump> <user name> <text>...
#
# Searched as UTF-16 and as UTF-8. Where a text is found decides (the memory ranges and names are taken from the dump's own streams):
#   process data   memory that Crashpad adds for the whole process: must not have any of the texts. As Crashpad comes, that is the environment
#                  block, the command line, the current directory and more (see build-sentry-native.sh, which takes them out)
#   thread block, elsewhere   must not have any either
#   module name    the path of a loaded program file: part of every dump, documented in README.md: allowed
#   stack          a thread's stack: can't be cleaned. The user name is allowed there (part of the settings folder's path, documented as well), but
#                  printed; the other texts are not
#   CPU registers  the saved registers of a thread: as a stack. A vector register holds 16 bytes or more of whatever text was copied last
#
# Linux and macOS:
#   check_minidump.py --platform linux|macos <minidump> --user <name> [--host <name>]... --marker <label>=<text>... --variable <NAME>...
#     --marker     a made-up text the test put into the environment or an argument: printed by its label only
#     --variable   the name of an environment variable: found as "NAME=" with nothing in front that would make it part of a longer name
#
# Searched as UTF-8, UTF-16 and UTF-32 (wchar_t). The container is the same as on Windows, the content differs: Crashpad copies no environment
# block of its own, but the kernel puts the strings of the arguments and the environment at the upper end of the main thread's stack, above the
# first frame, and Crashpad copies that stack from the stack pointer to its end. Kinds of memory:
#   arguments and environment   that upper part of the stack. Recognized by what the kernel puts below the strings: the number of arguments,
#                  the pointers to them, 0, the pointers to the variables, 0, then the auxiliary vector (Linux) or the "apple" strings (macOS),
#                  with every pointer leading further up in the same stack. It starts at the number of arguments and ends with the stack
#   stack in use, main thread / other thread   the rest of a stack: call frames
#   memory near a register   any other memory in the dump. Crashpad for Linux can add 512 bytes around the address in each register, if the program
#                  asks for it; ours doesn't. An address inside a stack counts as that part of the stack
#   module name    as on Windows
#   CPU registers  as on Windows
#   elsewhere      anything else in the file
# The rule:
#   markers, variables   nowhere
#   host name            only in a module name
#   user name            only in a module name, in a stack in use and in CPU registers (documented in README.md), but printed
# No dump, a dump of another platform, one without the main thread's stack, a missing or an empty text are failures, not a pass. A user or
# host name with one or two characters can't be told from other text: it is not looked for, and a note says so.
#
# Privacy: on the self-hosted Mac a dump holds a person's data. For Linux and macOS dumps there is no code that prints a text searched for or
# bytes of the dump, on any machine: only labels, names of variables, kinds of memory and numbers. The Windows part prints the memory around a hit,
# but only if RUNNER_ENVIRONMENT is "github-hosted" (set by the runner itself), and it refuses dumps of other platforms.
#
# Exit code 0: no text where it must not be; 1: found, or the file is no dump that can be checked.
import bisect
import os
import struct
import sys
import unicodedata

THREAD_LIST, MODULE_LIST, MEMORY_LIST, EXCEPTION, SYSTEM_INFO, MISC_INFO = 3, 4, 5, 6, 7, 15
PLATFORM_IDS = {"windows": 2, "macos": 0x8101, "linux": 0x8201}  # MINIDUMP_SYSTEM_INFO::PlatformId


def check_windows():
    if not all(sys.argv[2:]):
        sys.exit("FAILED: an empty text to look for")
    show_memory = os.environ.get("RUNNER_ENVIRONMENT") == "github-hosted"  # never on a person's computer
    path, user_name, texts = sys.argv[1], sys.argv[2], [t for t in sys.argv[2:] if t]
    with open(path, "rb") as f:
        data = f.read()

    def u32(pos): return struct.unpack_from("<I", data, pos)[0]
    def u64(pos): return struct.unpack_from("<Q", data, pos)[0]

    if data[:4] != b"MDMP":
        sys.exit("FAILED: no minidump")
    stream_count, directory = u32(8), u32(12)
    streams = {u32(directory + 12 * i): u32(directory + 12 * i + 8) for i in range(stream_count)}  # type -> offset
    for needed in (THREAD_LIST, MODULE_LIST, MEMORY_LIST):
        if needed not in streams:
            sys.exit(f"FAILED: the dump has no stream of type {needed}")
    if SYSTEM_INFO in streams and u32(streams[SYSTEM_INFO] + 20) != PLATFORM_IDS["windows"]:
        sys.exit("FAILED: no dump of Windows: use --platform")

    # threads: MINIDUMP_THREAD, 48 bytes: ..., Teb at 16, Stack at 24 (address, size, file offset)
    # ThreadContext at 40 (size, file offset); the context of the crash: MINIDUMP_EXCEPTION_STREAM, at 160
    pos = streams[THREAD_LIST]
    thread_blocks = set()
    stacks = set()
    contexts = [streams[EXCEPTION] + 160] if EXCEPTION in streams else []
    for i in range(u32(pos)):
        thread = pos + 4 + 48 * i
        thread_blocks.add(u64(thread + 16))
        stacks.add(u32(thread + 36))
        contexts.append(thread + 40)
    contexts = [(u32(c + 4), u32(c + 4) + u32(c)) for c in contexts]

    # modules: MINIDUMP_MODULE, 108 bytes: ..., ModuleNameRva at 20; the name: size in bytes, then UTF-16
    pos = streams[MODULE_LIST]
    names = set()
    name_ranges = []
    for i in range(u32(pos)):
        rva = u32(pos + 4 + 108 * i + 20)
        size = u32(rva)
        name = data[rva + 4:rva + 4 + size].decode("utf-16-le", "replace").lower()
        names |= {name, name.replace("/", "\\").rsplit("\\", 1)[-1]}
        name_ranges.append((rva, rva + 4 + size))

    # memory: MINIDUMP_MEMORY_DESCRIPTOR, 16 bytes: address, size, file offset
    pos = streams[MEMORY_LIST]
    ranges = []
    for i in range(u32(pos)):
        address, size, rva = u64(pos + 4 + 16 * i), u32(pos + 4 + 16 * i + 8), u32(pos + 4 + 16 * i + 12)
        if rva in stacks:
            kind = "stack"
        elif address in thread_blocks:
            kind = "thread block"
        elif data[rva:rva + size].decode("utf-16-le", "replace").rstrip("\0").lower() in names:
            kind = "module name"  # of the loader's module list
        else:
            kind = "process data"
        ranges.append((rva, rva + size, kind))

    def where(offset):
        for begin, end, kind in ranges:
            if begin <= offset < end:
                return kind
        if any(begin <= offset < end for begin, end in contexts):
            return "CPU registers"
        return "module name" if any(begin <= offset < end for begin, end in name_ranges) else "elsewhere"

    lower = data.lower()  # bytes.lower() changes ASCII letters only, in UTF-16 too
    failed = False
    kinds = [kind for _, _, kind in ranges]
    print(f"dump: {len(data)} bytes, {len(stacks)} threads, {len(names)} module names, {kinds.count('process data')} ranges of process data")
    for number, text in enumerate(texts):
        found = {}
        for needle in (text.encode("utf-16-le"), text.encode()):
            offset = lower.find(needle.lower())
            while offset >= 0:
                kind = where(offset)
                context = data[max(0, offset - 24):offset + len(needle) + 48]
                context = context.decode("utf-16-le" if needle[1:2] == b"\0" else "latin-1", "replace")
                found.setdefault(kind, []).append("".join(c if " " <= c <= "~" else "." for c in context))
                offset = lower.find(needle.lower(), offset + 1)
        for kind, contexts in found.items():
            allowed = kind == "module name" or (kind in ("stack", "CPU registers") and text == user_name)
            failed |= not allowed
            if show_memory:
                print(f"{'note' if allowed else 'FAILED'}: {text!r} is in the dump: {kind}, {len(contexts)}x, e.g. \"{contexts[0]}\"")
            else:
                print(f"{'note' if allowed else 'FAILED'}: text {number + 1} is in the dump: {kind}, {len(contexts)}x")
    sys.exit(1 if failed else 0)


ARGUMENTS, NEAR_REGISTER, MODULE_NAME, REGISTERS, ELSEWHERE = \
    "arguments and environment", "memory near a register", "module name", "CPU registers", "elsewhere"
MAIN_STACK, OTHER_STACK = "stack in use, main thread", "stack in use, other thread"
MIN_MAIN_STACK = 512  # bytes: less can't be the frames of main()


def find_arguments(platform, address, memory):
    """Looks in a stack for what the kernel puts there at the start of a program: returns (offset of the number of arguments, number of
    arguments, number of variables) or None. The arrays are read as the program left them: unsetenv() moves the pointers down and leaves
    a second 0 behind; setenv() moves the array elsewhere and leaves this one as it was."""
    start = -address % 8
    words = struct.unpack_from(f"<{(len(memory) - start) // 8}Q", memory, start)
    end = address + len(memory)

    def pointers(i):  # number of pointers from words[i] on that lead further up in this stack
        n = 0
        while i + n < len(words) and address + start + 8 * (i + n) < words[i + n] < end:
            n += 1
        return n

    for i, count in enumerate(words):
        if not 1 <= count <= 0x10000 or i + 1 + count >= len(words) or words[i + 1 + count] != 0 or pointers(i + 1) != count:
            continue
        env = i + 1 + count + 1
        variables = pointers(env)
        pos = env + variables
        if pos >= len(words) or words[pos] != 0:
            continue
        while pos < len(words) and words[pos] == 0:
            pos += 1
        if platform == "linux":  # the auxiliary vector: pairs of a small number and a value, up to number 0
            keys = set()
            while pos + 1 < len(words) and 0 < words[pos] < 0x100:
                keys.add(words[pos])
                pos += 2
            found = pos < len(words) and words[pos] == 0 and {3, 9, 25} <= keys  # AT_PHDR, AT_ENTRY, AT_RANDOM: always there
        else:
            found = any(memory.startswith(b"executable_path=", words[pos + k] - address) for k in range(pointers(pos)))
        if found:
            return start + 8 * i, count, variables
    return None


class Dump:
    """The parts of a dump of Linux or macOS that Crashpad wrote. ValueError: not such a dump (the text says why, without content of the dump)."""

    def __init__(self, data, platform):
        self.data = data
        if data[:4] != b"MDMP":
            raise ValueError("no minidump")
        stream_count, directory = self.u32(8), self.u32(12)
        streams = {self.u32(directory + 12 * i): self.u32(directory + 12 * i + 8) for i in range(stream_count)}
        for needed in (THREAD_LIST, MODULE_LIST, MEMORY_LIST, SYSTEM_INFO, MISC_INFO):
            if needed not in streams:
                raise ValueError(f"the dump has no stream of type {needed}")
        if self.u32(streams[SYSTEM_INFO] + 20) != PLATFORM_IDS[platform]:
            raise ValueError(f"no dump of {platform}")

        # threads: MINIDUMP_THREAD, 48 bytes: ThreadId at 0, ..., Stack at 24 (address, size, file offset), ThreadContext at 40 (size, file
        # offset); the context of the crash: MINIDUMP_EXCEPTION_STREAM, at 160
        pos = streams[THREAD_LIST]
        threads = []
        contexts = [streams[EXCEPTION] + 160] if EXCEPTION in streams else []
        for i in range(self.u32(pos)):
            thread = pos + 4 + 48 * i
            threads.append((self.u32(thread), self.u64(thread + 24), self.u32(thread + 32), self.u32(thread + 36)))
            contexts.append(thread + 40)
        self.contexts = [(self.u32(c + 4), self.u32(c + 4) + self.u32(c)) for c in contexts]
        self.thread_count = len(threads)
        # the main thread: on Linux its ID is the process ID (MINIDUMP_MISC_INFO: ProcessId at 8); macOS lists it first
        process_id = self.u32(streams[MISC_INFO] + 8)
        main = [t for t in threads if t[0] == process_id] if platform == "linux" else threads[:1]
        if len(main) != 1:
            raise ValueError("the main thread is not in the dump")
        self.main_stack_size = main[0][2]
        if self.main_stack_size < MIN_MAIN_STACK:
            raise ValueError(f"the stack of the main thread is not in the dump ({self.main_stack_size} bytes)")

        # parts of the address space with a known kind: (address, end, kind)
        self.stacks = []
        self.arguments = None  # (size, number of arguments, number of variables)
        file_ranges = []  # (file offset, end, address)
        for thread in threads:
            _, address, size, rva = thread
            if size == 0:
                continue
            if rva + size > len(data):
                raise ValueError("the dump is cut off")
            file_ranges.append((rva, rva + size, address))
            top = size
            found = find_arguments(platform, address, data[rva:rva + size])
            if found:
                top = found[0]
                self.arguments = (size - top, found[1], found[2])
                self.stacks.append((address + top, address + size, ARGUMENTS))
            self.stacks.append((address, address + top, MAIN_STACK if thread is main[0] else OTHER_STACK))

        # memory: MINIDUMP_MEMORY_DESCRIPTOR, 16 bytes: address, size, file offset. The stacks are listed here again
        pos = streams[MEMORY_LIST]
        known = {begin for begin, _, _ in file_ranges}
        self.other_ranges = 0
        for i in range(self.u32(pos)):
            item = pos + 4 + 16 * i
            address, size, rva = self.u64(item), self.u32(item + 8), self.u32(item + 12)
            if size and rva not in known:
                if rva + size > len(data):
                    raise ValueError("the dump is cut off")
                file_ranges.append((rva, rva + size, address))
                self.other_ranges += 1
        self.file_ranges = sorted(file_ranges)
        self.begins = [begin for begin, _, _ in self.file_ranges]

        # modules: MINIDUMP_MODULE, 108 bytes: ..., ModuleNameRva at 20; the name: size in bytes, then UTF-16
        pos = streams[MODULE_LIST]
        self.names = []
        for i in range(self.u32(pos)):
            rva = self.u32(pos + 4 + 108 * i + 20)
            self.names.append((rva, rva + 4 + self.u32(rva)))
        if not self.names:
            raise ValueError("the dump has no modules")

    def u32(self, pos): return struct.unpack_from("<I", self.data, pos)[0]
    def u64(self, pos): return struct.unpack_from("<Q", self.data, pos)[0]

    def kind(self, offset):
        """what the byte at this offset of the file is"""
        i = bisect.bisect_right(self.begins, offset) - 1
        if i >= 0 and offset < self.file_ranges[i][1]:
            address = self.file_ranges[i][2] + offset - self.file_ranges[i][0]
            return next((kind for begin, end, kind in self.stacks if begin <= address < end), NEAR_REGISTER)
        if any(begin <= offset < end for begin, end in self.contexts):
            return REGISTERS
        return MODULE_NAME if any(begin <= offset < end for begin, end in self.names) else ELSEWHERE

    def count(self, text, ignore_case, whole_word):
        """{kind of memory: how often the text is there}. whole_word: no letter, digit or underscore in front and, after a word, behind.
        ignore_case: ASCII letters in any case; others as given, all in lower or all in upper case, each composed and decomposed (macOS)"""
        data = self.data.lower() if ignore_case else self.data  # bytes.lower() changes ASCII letters only
        result = {}
        for encoding, width in (("utf-8", 1), ("utf-16-le", 2), ("utf-32-le", 4)):
            def word_char(pos):
                unit = data[pos:pos + width] if pos >= 0 else b""
                return len(unit) == width and not any(unit[1:]) and (unit[:1].isalnum() or unit[:1] == b"_")

            needles = {text.encode(encoding)}
            if ignore_case:  # bytes.lower() on both sides: str.lower() would change what the data still has
                needles = {unicodedata.normalize(form, variant).encode(encoding).lower()
                           for variant in (text, text.lower(), text.upper()) for form in ("NFC", "NFD")} | {text.encode(encoding).lower()}
            for needle in needles:
                offset = data.find(needle)
                while offset >= 0:
                    if not whole_word or not (word_char(offset - width) or (text[-1:].isalnum() and word_char(offset + len(needle)))):
                        kind = self.kind(offset)
                        result[kind] = result.get(kind, 0) + 1
                    offset = data.find(needle, offset + 1)
        return result


def check_posix(args):
    platform, path, options = args[0], args[1], args[2:]
    if platform not in ("linux", "macos"):
        raise ValueError("--platform must be linux or macos")
    given = {"--user": [], "--host": [], "--marker": [], "--variable": []}
    if len(options) % 2 or any(name not in given for name in options[::2]):
        raise ValueError("wrong arguments")  # not which: they may be private
    for name, value in zip(options[::2], options[1::2]):
        given[name].append(value)

    # what to look for: (label, text, ignore case, whole word, kinds of memory where it is allowed)
    searches = []
    for marker in given["--marker"]:
        label, separator, text = marker.partition("=")
        if not separator:
            raise ValueError("a marker without a label")
        if len(text) < 8:
            raise ValueError(f"marker {label!r} is empty or too short to be recognized")
        searches.append((f"marker {label!r}", text, True, False, ()))
    for name in given["--variable"]:
        if not name.isidentifier():
            raise ValueError("a variable without a name")
        searches.append((f"variable {name}=", name + "=", False, True, ()))
    if not given["--marker"] or not given["--variable"] or not given["--user"] or not given["--host"]:
        raise ValueError("--marker, --variable, --user and --host are needed")
    for label, names, allowed in (("host name", given["--host"], (MODULE_NAME,)),
                                  ("user name", given["--user"], (MODULE_NAME, MAIN_STACK, OTHER_STACK, REGISTERS))):
        for name in dict.fromkeys(names):
            if not name:
                raise ValueError(f"the {label} is empty")
            if len(name) < 3:
                print(f"note: a {label} is too short to be recognized: not looked for")
            else:
                searches.append((label, name, True, True, allowed))

    with open(path, "rb") as f:
        dump = Dump(f.read(), platform)
    print(f"{platform} dump: {len(dump.data)} bytes, {dump.thread_count} threads, {len(dump.names)} modules, {dump.other_ranges} ranges besides the stacks; "
          f"the main thread's stack: {dump.main_stack_size} bytes")
    if dump.arguments:
        print("arguments and environment: {} bytes with {} arguments and {} variables are in the dump".format(*dump.arguments))
    else:
        print("arguments and environment: not recognized in the dump")

    failed = False
    for label, text, ignore_case, whole_word, allowed in searches:
        for kind, count in sorted(dump.count(text, ignore_case, whole_word).items()):
            failed |= kind not in allowed
            print(f"{'note' if kind in allowed else 'FAILED'}: {label} is in the dump: {kind}, {count}x")
    print(f"looked for {len(searches)} texts: {'FAILED' if failed else 'none where it must not be'}")
    return 1 if failed else 0


def main():
    if sys.argv[1:2] != ["--platform"]:
        check_windows()
    try:
        result = check_posix(sys.argv[2:])
    except ValueError as e:
        sys.exit(f"FAILED: {e}" if type(e) is ValueError else "FAILED: the dump can't be read")  # a UnicodeError has the text in it
    except Exception as e:  # no traceback: nothing of the dump or the arguments in the log
        sys.exit(f"FAILED: the dump can't be read ({type(e).__name__})")
    sys.exit(result)


main()
