#!/usr/bin/env python3
# Looks for private texts in a Windows crash dump, as UTF-16 and as UTF-8 (python3 standard library only). Used by Tests/sentry/run-windows.sh.
#
#   check_minidump.py <minidump> <user name> <text>...
#
# Where a text is found decides (the memory ranges and names are taken from the dump's own streams):
#   process data   memory that Crashpad adds for the whole process: must not have any of the texts. As Crashpad comes, that is the environment
#                  block, the command line, the current directory and more (see build-sentry-native.sh, which takes them out)
#   thread block, elsewhere   must not have any either
#   module name    the path of a loaded program file: part of every dump, documented in README.md: allowed
#   stack          a thread's stack: can't be cleaned. The user name is allowed there (part of the settings folder's path, documented as well), but
#                  printed; the other texts are not
# Exit code 0: no text where it must not be; 1: found, or the file is no dump that can be checked.
import struct
import sys

THREAD_LIST, MODULE_LIST, MEMORY_LIST = 3, 4, 5


def main():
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

    # threads: MINIDUMP_THREAD, 48 bytes: ..., Teb at 16, Stack at 24 (address, size, file offset)
    pos = streams[THREAD_LIST]
    thread_blocks = set()
    stacks = set()
    for i in range(u32(pos)):
        thread = pos + 4 + 48 * i
        thread_blocks.add(u64(thread + 16))
        stacks.add(u32(thread + 36))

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
        return "module name" if any(begin <= offset < end for begin, end in name_ranges) else "elsewhere"

    lower = data.lower()  # bytes.lower() changes ASCII letters only, in UTF-16 too
    failed = False
    kinds = [kind for _, _, kind in ranges]
    print(f"dump: {len(data)} bytes, {len(stacks)} threads, {len(names)} module names, {kinds.count('process data')} ranges of process data")
    for text in texts:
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
            allowed = kind == "module name" or (kind == "stack" and text == user_name)
            failed |= not allowed
            print(f"{'note' if allowed else 'FAILED'}: {text!r} is in the dump: {kind}, {len(contexts)}x, e.g. \"{contexts[0]}\"")
    sys.exit(1 if failed else 0)


main()
