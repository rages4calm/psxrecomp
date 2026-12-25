#!/usr/bin/env python3
"""A changed save state format must get a new number.

A later build loads an older state when the format numbers match, so a format
change without a new number would load wrong data.
This test keeps a fingerprint (comments and spacing ignored) in
save_state_format.txt of the functions in PARTS, which write, read or check a
state section, and of what they name in the same file: other functions that
take the wire (PstW, PstR), constants, and enums, whose numbers may be stored.
It fails when one differs. A helper in another file, or one that does not take
the wire, is covered only when PARTS lists it.

When it fails, look at the named functions:
  * What is stored, or what it means, changed: raise BOOT_STATE_VERSION, or
    BOOT_STATE_FORMAT_REVISION where the version stays, in boot_state.h. Then run
    this file with --update.
  * Only the code around it changed, and old states still load correctly: run it
    with --update --same-format.
"""

from __future__ import annotations

import argparse
import hashlib
import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
RECORD = Path(__file__).with_name("save_state_format.txt")
HEADER = "runtime/include/boot_state.h"
NUMBERS = ("BOOT_STATE_VERSION", "BOOT_STATE_VERSION_WITHOUT_HOST",
           "BOOT_STATE_VERSION_MIN_READ", "BOOT_STATE_FORMAT_REVISION")

# Every name pattern must match something, so a rename cannot drop a part.
PARTS = {
    "runtime/src/boot_state.c": [
        r"write_\w*section\w*", r"write_header_le", r"boot_state_save_to",
        r"boot_state_build_words", r"boot_state_parse_header",
        r"boot_state_(?:ram|layout)_cookie", r"apply_section", r"validate_section",
        r"resume_\w+_parse", r"BS_\w+", r"\w+_WIRE_BYTES"],
    HEADER: [r"enum:BS_SEC_CPU"],
    "runtime/include/mod_memory.h": [r"psx_mod_memory_layout_cookie_for"],
    "runtime/include/pst_wire.h": [r"pst_[wr]_\w+"],
    "runtime/src/gpu.c": [r"gpu_snap_\w+", r"gpu_snapshot_\w+"],
    "runtime/src/spu.c": [r"spu_[wr]_voice", r"spu_snapshot_(?!part_)\w+",
                          r"spu_cd_snapshot_\w+", r"spu_kept_snapshot_\w+",
                          r"SPU_\w*WIRE_BYTES", r"SPU_SNAPSHOT_\w+"],
    "runtime/src/cdrom.c": [r"cdrom_snap_\w+", r"cdrom_snapshot_\w+"],
    "runtime/src/dma.c": [r"dma_[wr]_\w+", r"dma_snapshot_\w+", r"DMA_\w*WIRE\w*"],
    "runtime/src/sio.c": [r"sio_snap_\w+", r"sio_snapshot_\w+", r"SIO_SNAP_\w+"],
    "runtime/src/mdec.c": [r"mdec_snap_\w+", r"mdec_snapshot_\w+", r"MDEC_SNAP_\w+"],
    "runtime/src/memory.c": [r"psx_mod_memory_snapshot_\w+", r"memory_control_[gs]et"],
    "runtime/src/timers.c": [r"timers_[gs]et_snapshot"],
    "runtime/src/interrupts.c": [r"interrupts_resume_timing_[gs]et"],
    "runtime/src/dirty_ram_interp.c": [r"dirty_ram_ld_delay_(?:save|restore|load)"],
    "runtime/src/psx_cycles.c": [r"psx_guest_cycle_scale_(?:snapshot|restore)"],
    "runtime/src/mod_snapshot.c": [r"psx_mod_snapshot_(?:validate|read|capture)",
                                   r"parse_records"],
}

TOKENS = re.compile(r'"(?:\\.|[^"\\])*"|\'(?:\\.|[^\'\\])*\'|/\*.*?\*/|//[^\n]*', re.S)
FUNCTION = re.compile(r"^(?:[A-Za-z_][\w \t*]*?[ \t*])(\w+)[ \t]*\(([^;{}]*)\)\s*\{", re.M)
DEFINE = re.compile(r"^[ \t]*#[ \t]*define[ \t]+(\w+)((?:[^\\\n]|\\.|\\\n)*)", re.M)
ENUM = re.compile(r"typedef\s+enum[^{;]*\{([^}]*)\}\s*(\w+)\s*;")
WIRE = re.compile(r"[^{]*\bPst[WR]\b")
SKIP = {"if", "for", "while", "switch", "return", "else"}


def strip_comments(text: str) -> str:
    return TOKENS.sub(lambda m: " " if m[0].startswith("/") else m[0], text)


def block_end(text: str, start: int) -> int:
    """The index after the block that opens at text[start]: the end of its line
    if it closes there, else the first brace in column 0. Counting braces would
    fail on a function whose #if alternatives each open one."""
    line_end = text.find("\n", start)
    line = text[start:line_end if line_end >= 0 else len(text)]
    if line.count("{") == line.count("}"):
        return start + len(line)
    return text.index("\n}", start) + 2


def definitions(text: str):
    """(name, source) of each function and object-like constant."""
    for m in FUNCTION.finditer(text):
        if m[1] not in SKIP:
            yield m[1], text[m.start():block_end(text, m.end() - 1)]
    for m in DEFINE.finditer(text):
        yield m[1], m[0]


def named(text: str, found: list, covered: list):
    """(name, source) of what the covered functions name, step by step: functions
    that take the wire, constants and enums (also by one of their values)."""
    known = [(n, s) for n, s in found if s.lstrip().startswith("#") or WIRE.match(s)]
    owner = {}
    for m in ENUM.finditer(text):
        known.append((m[2], m[0]))
        owner.update(dict.fromkeys(re.findall(r"\b[A-Z]\w+", m[1]), m[2]))
    seen = {n for n, _ in covered}
    work = [s for _, s in covered]
    while work:
        for word in re.findall(r"\w+", work.pop()):
            word = owner.get(word, word)
            if word in seen:
                continue
            hits = [d for d in known if d[0] == word]
            if hits:
                seen.add(word)
                work += [s for _, s in hits]
                yield from hits


def digest(source: str) -> str:
    return hashlib.sha256(re.sub(r"\s+", "", source).encode()).hexdigest()[:16]


def fingerprints(read) -> dict[str, str]:
    result: dict[str, str] = {}
    for path, patterns in PARTS.items():
        def add(name: str, source: str) -> None:
            key = f"{path.rsplit('/', 1)[1]}:{name}"
            # Alternatives under #if share a name; keep them all.
            result[key] = digest(result.get(key, "") + digest(source))

        covered = []
        text = strip_comments(read(path).replace("\r\n", "\n"))
        found = list(definitions(text))
        for pattern in patterns:
            if pattern.startswith("enum:"):
                start = text.index("enum", text.rindex("}", 0, text.index(pattern[5:])))
                hits = [(pattern, text[start:block_end(text, text.index("{", start))])]
            else:
                hits = [d for d in found if re.fullmatch(pattern, d[0])]
            if not hits:
                raise SystemExit(f"{path}: nothing matches {pattern}; update PARTS in {__file__}")
            for name, source in hits:
                add(name, source)
            covered += hits
        for name, source in named(text, found, covered):
            add(name, source)
    return result


def numbers(read) -> dict[str, str]:
    text = read(HEADER)
    return {n: re.search(rf"#define {n}\s+(\w+)", text)[1] for n in NUMBERS}


def load() -> dict[str, str]:
    lines = RECORD.read_text(encoding="utf-8").splitlines()
    return dict(line.split() for line in lines if line and not line.startswith("#"))


def self_test() -> None:
    base = 'static int w(PstW *w) {\n    /* note */ return p("/*x*/", 4);\n}\n'
    names = lambda text: {n: digest(s) for n, s in definitions(strip_comments(text))}
    assert names(base) == names(base.replace("/* note */", "// other\n   "))
    assert names(base) != names(base.replace("4", "8"))
    assert names(base) != names(base.replace("/*x*/", "/*y*/"))
    text = ("#define SHIFT 4\n#define OTHER 5\n"
            "typedef enum { IDLE, BUSY } Step;\ntypedef enum { UP } Unused;\n"
            "static int slot_w(PstW *w) {\n    return u8(w, BUSY << SHIFT);\n}\n"
            "static int unrelated(int a) {\n    return a;\n}\n"
            "int snapshot(PstW *w) {\n    return slot_w(w) + unrelated(1);\n}\n")
    found = list(definitions(text))
    start = [d for d in found if d[0] == "snapshot"]
    assert [n for n, _ in named(text, found, start)] == ["slot_w", "Step", "SHIFT"]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--update", action="store_true", help="record the current format")
    parser.add_argument("--same-format", action="store_true",
                        help="with --update: old states still load correctly")
    args = parser.parse_args()
    self_test()

    read = lambda path: (ROOT / path).read_text(encoding="utf-8")
    now = {**numbers(read), **fingerprints(read)}
    old = load() if RECORD.exists() else {}
    changed = sorted(k for k in now.keys() | old.keys()
                     if k not in NUMBERS and now.get(k) != old.get(k))
    raised = any(now[n] != old.get(n) for n in NUMBERS)

    if args.update:
        if changed and not raised and not args.same_format:
            print("The format code changed but no number was raised:\n  " + "\n  ".join(changed))
            print("Raise one in boot_state.h, or add --same-format if old states still load.")
            return 1
        body = "".join(f"{k} {v}\n" for k, v in now.items())
        RECORD.write_text("# Written by test_save_state_format.py --update\n" + body,
                          encoding="utf-8", newline="\n")
        print(f"recorded {len(now) - len(NUMBERS)} parts")
        return 0

    if changed or raised:
        print("The save state format code or its number changed:\n  " +
              "\n  ".join(changed or [f"{n} {old.get(n)} -> {now[n]}" for n in NUMBERS
                                      if now[n] != old.get(n)]))
        print(__doc__.split("\n\n")[-1])
        return 1
    print(f"save state format: {len(now) - len(NUMBERS)} parts unchanged")
    return 0


if __name__ == "__main__":
    sys.exit(main())
