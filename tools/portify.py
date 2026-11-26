#!/usr/bin/env python3
"""Make a build-local copy of the decomp that compiles natively for the PS Vita.

The decomp (src/, include/) stays read-only and byte-matching. This writes a
transformed copy under <out>/src and <out>/include:

  * DS hardware addresses in pointer casts, `(T *)0x04000000`, become
    `(T *)DS_ADDR(0x04000000)`: I/O, palette, VRAM and OAM, and the shared work
    area at the top of main RAM, live wherever the platform layer allocated them
    (platform/vita/memory.c, g_ds_off).
  * mwcc `asm` functions are removed. The platform layer (platform/, port/)
    supplies native versions: they are SDK primitives (interrupts, caches,
    BIOS calls, memory copies, matrix helpers, context switches) and the
    compiler's own runtime.
  * Stores to I/O registers with side effects (the 3D command ports, VRAMCNT,
    IF) become PORT_IO_WRITE calls, so the platform layer sees them
    (portify_io.py).
  * types.h: 64-bit integers keep mwcc's 4-byte alignment (struct layouts and
    the decomp's size asserts depend on it), and size_t is the host's.
  * Definitions of the functions port/sdk replaces (port/replaced.txt) become
    weak. GCC neither inlines nor constant-propagates a weak definition, so the
    decomp's other functions in the same file call the port's version too.

Run as:  portify.py <decomp root> <out dir>
It rewrites only files whose output changed, so incremental builds stay quick.
It writes <out>/portify-report.txt listing every change.
"""
import os
import re
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from portify_externs import (alias_block_externs, give_cxx_linkage,  # noqa: E402
                             strip_asm_statements)
from portify_fixes import CXX_LINKAGE, TEXT_FIXES  # noqa: E402
from portify_io import collect_io_registers, route_io_writes  # noqa: E402

DECOMP, OUT = sys.argv[1], sys.argv[2]
IO_REGISTERS = {}

# DS address areas that are platform-allocated on the Vita (see platform/port.h), with or without the leading zero
# (the decomp writes 0x6800000 as well as 0x06800000).
HW_ADDR = r"0x0?(?:4[01][0-9a-fA-F]{5}|5[0-9a-fA-F]{6}|6[0-9a-fA-F]{6}|7[0-9a-fA-F]{6}|27[ef][0-9a-fA-F]{4}|8[0-9a-fA-F]{6})"
# `(type *)ADDR` or `(type *) ADDR`: the cast must end in '*' so plain integers stay alone.
CAST_ADDR = re.compile(r"(\(\s*(?:const\s+|volatile\s+)*[A-Za-z_][A-Za-z0-9_ ]*\*\s*(?:const\s*|volatile\s*)*\)\s*)(" + HW_ADDR + r")\b(?!\s*\))?")

ASM_FUNC = re.compile(r"^[ \t]*(?:extern[ \t]+\"C\"[ \t]+)?(?:static[ \t]+)?(?:inline[ \t]+)?asm[ \t]+[^;{]*?\b([A-Za-z_][A-Za-z0-9_]*)[ \t]*\([^;{]*\)[^;{]*(\{|$)", re.M)

report = []

# port/replaced.txt: decomp functions the port defines natively (port/sdk).
with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "port", "replaced.txt")) as f:
    REPLACED = [ln.split("#")[0].strip() for ln in f if ln.split("#")[0].strip()]
# A definition at column 0: return type, the name, the parameters, then the body's brace.
REPLACED_DEF = re.compile(r"^(?=[A-Za-z_])([\w \t*]*?[ \t*])("
                          + "|".join(map(re.escape, REPLACED)) + r")[ \t]*\([^;{]*\)\s*\{", re.M)


def weaken_replaced(text, path):
    def sub(m):
        report.append(f"{path}: weak definition of {m.group(2)}")
        return "__attribute__((weak)) " + m.group(0)
    return REPLACED_DEF.sub(sub, text)


def strip_asm_functions(text, path):
    """Remove every `asm <ret> name(args) { ... }` definition (mwcc inline-assembly functions)."""
    out, pos = [], 0
    while True:
        m = ASM_FUNC.search(text, pos)
        if not m:
            out.append(text[pos:])
            break
        brace = text.find("{", m.start())
        semi = text.find(";", m.start())
        if brace < 0 or (0 <= semi < brace):  # a declaration, not a definition: keep it as a plain prototype
            out.append(text[pos:m.start()])
            line_end = text.find(";", m.start()) + 1
            out.append(re.sub(r"\basm\s+", "", text[m.start():line_end], count=1))
            pos = line_end
            continue
        depth, i = 0, brace
        while i < len(text):
            c = text[i]
            if c == "{":
                depth += 1
            elif c == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        if depth != 0:
            raise SystemExit(f"{path}: unbalanced asm function {m.group(1)}")
        out.append(text[pos:m.start()])
        out.append(f"/* PORT: asm function {m.group(1)} removed; the platform layer provides it. */")
        report.append(f"{path}: removed asm {m.group(1)}")
        pos = i + 1
    return "".join(out)


def wrap_hw_addresses(text, path):
    def repl(m):
        report.append(f"{path}: DS_ADDR({m.group(2)})")
        return f"{m.group(1)}DS_ADDR({m.group(2)})"
    return CAST_ADDR.sub(repl, text)


def fix_types_h(text):
    text = text.replace("typedef unsigned long long u64;",
                        "typedef unsigned long long u64 __attribute__((aligned(4))); /* PORT: mwcc aligns 64-bit types to 4 */")
    text = text.replace("typedef signed long long   s64;",
                        "typedef signed long long   s64 __attribute__((aligned(4)));")
    text = text.replace("#ifdef _MSC_VER\n#include <stddef.h>", "#if 1 /* PORT: the host's size_t */\n#include <stddef.h>")
    text = text.replace("#ifdef _MSC_VER\n#include <stdint.h>", "#if 1 /* PORT: the host's intptr_t */\n#include <stdint.h>")
    return text


# mwcc pragmas mean nothing to GCC, except that ARM GCC also knows `#pragma long_calls`: it ignores
# the on/off argument, so every function declared after it gets the long_call attribute and
# pointer-to-member types stop matching. Comment them all out, keeping only `#pragma once`.
MWCC_PRAGMA = re.compile(r"^([ \t]*)#[ \t]*pragma[ \t]+(?!once\b)((?:[^\n]*\\\n)*[^\n]*)$", re.M)


def neutralize_pragmas(text):
    return MWCC_PRAGMA.sub(lambda m: f"{m.group(1)}/* PORT: mwcc #pragma {m.group(2).replace('*/', '* /')} */", text)


def apply_fixes(rel, text):
    for old, new in TEXT_FIXES.get(rel, []):
        if text.count(old) != 1:
            raise SystemExit(f"portify: fix for {rel} matches {text.count(old)} times, not once: {old!r}")
        text = text.replace(old, new)
        report.append(f"{rel}: fixed {old.splitlines()[0].strip()!r}")
    return text


def transform(rel, text):
    text = apply_fixes(rel, text)
    if "pragma" in text:
        text = neutralize_pragmas(text)
    if rel.startswith("src/") and "extern" in text:
        text, names = alias_block_externs(text)
        if names:
            report.append(f"{rel}: aliased block-scope externs {', '.join(names)}")
    if rel in CXX_LINKAGE:
        text, n = give_cxx_linkage(text, CXX_LINKAGE[rel])
        report.append(f"{rel}: C++ linkage for {n} declarations of {', '.join(CXX_LINKAGE[rel])}")
    if rel == "include/types.h":
        text = fix_types_h(text)
    if "asm" in text:
        text = strip_asm_functions(text, rel)
        text, n = strip_asm_statements(text)
        if n:
            report.append(f"{rel}: {n} asm statements removed")
    text = route_io_writes(text, IO_REGISTERS, report, rel)
    text = wrap_hw_addresses(text, rel)
    if rel.startswith("src/") and any(name in text for name in REPLACED):
        text = weaken_replaced(text, rel)
    return text


def main():
    global IO_REGISTERS
    IO_REGISTERS = collect_io_registers(DECOMP)
    written = 0
    for top in ("src", "include"):
        for root, _dirs, files in os.walk(os.path.join(DECOMP, top)):
            for name in files:
                if not name.endswith((".c", ".cpp", ".h", ".hpp", ".inc")):
                    continue
                src = os.path.join(root, name)
                rel = os.path.relpath(src, DECOMP).replace("\\", "/")
                with open(src, encoding="utf-8", errors="surrogateescape") as f:
                    text = f.read()
                new = transform(rel, text)
                dst = os.path.join(OUT, rel)
                os.makedirs(os.path.dirname(dst), exist_ok=True)
                old = None
                if os.path.exists(dst):
                    with open(dst, encoding="utf-8", errors="surrogateescape") as f:
                        old = f.read()
                if old != new:
                    with open(dst, "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
                        f.write(new)
                    written += 1
    with open(os.path.join(OUT, "portify-report.txt"), "w") as f:
        f.write("\n".join(report) + "\n")
    print(f"portify: {written} files written, {len(report)} changes")


main()
