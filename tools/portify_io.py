"""Writes to DS I/O registers with side effects, routed to the platform layer (port/sdk/hw.c port_io_write).

On the DS a store to a geometry command port (0x04000400 GXFIFO, 0x04000440..0x040005ff the command ports) feeds
the 3D engine, a store to VRAMCNT remaps VRAM, and a store to IF acknowledges interrupts. After portify the
register macros are plain memory, so such a store would change a word nobody reads: the 3D engine never sees
`reg_G3X_GXFIFO = G3OP_MTX_LOAD_4x4`, takes the matrix that follows for commands and falls out of step.

collect_io_registers finds the macros the decomp defines as `(*(volatile T *)0xADDR)` at such an address;
route_io_writes turns every plain assignment to one, `NAME = value`, into `PORT_IO_WRITE(NAME, value)`
(port/include/port_prefix.h), as is a store through a pointer the code took to one. Compound assignments to them
do not occur in the decomp.
"""
import os
import re

REG_DEFINE = re.compile(
    r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)[ \t]+\(\s*\*\s*\(\s*(?:volatile\s+)?\w+(?:\s+volatile)?\s*\*\s*\)\s*"
    r"(0x[0-9a-fA-F]+)\s*\)", re.M)


def side_effects(addr):
    return (0x04000400 <= addr < 0x04000600 or 0x04000240 <= addr < 0x0400024a or addr == 0x04000214)


def collect_io_registers(decomp):
    names = {}
    for top in ("include", "src"):
        for root, _dirs, files in os.walk(os.path.join(decomp, top)):
            for name in files:
                if not name.endswith((".c", ".cpp", ".h", ".hpp", ".inc")):
                    continue
                with open(os.path.join(root, name), encoding="utf-8", errors="surrogateescape") as f:
                    text = f.read()
                for m in REG_DEFINE.finditer(text):
                    if side_effects(int(m.group(2), 16)):
                        names[m.group(1)] = int(m.group(2), 16)
    return names


def _value_end(text, i, preprocessor):
    """The end of the assigned expression starting at i: a `;`, `,` or unmatched closing bracket at depth 0, or the
    end of a #define line."""
    depth = 0
    while i < len(text):
        c = text[i]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            if depth == 0:
                return i
            depth -= 1
        elif c in ";," and depth == 0:
            return i
        elif c == "\n" and preprocessor and text[i - 1] != "\\":
            return i
        i += 1
    return i


def route_io_writes(text, names, report, path):
    if not names:
        return text
    alternatives = "|".join(sorted(names, key=len, reverse=True))
    # A pointer taken to one of them and stored through (G3i_PerspectiveW_: `port = &reg_G3_MTX_LOAD_4x4;` and then
    # `*port = xScale;` sixteen times): the stores through it are routed too.
    aliases = set(re.findall(r"\b([A-Za-z_]\w*)\s*=\s*&\s*(?:" + alternatives + r")\s*;", text))
    targets = alternatives + "".join(r"|\*\s*" + a + r"\b" for a in sorted(aliases))
    pattern = re.compile(r"(?<![\w.>])(" + targets + r")\s*=(?!=)\s*")
    out, pos = [], 0
    for m in pattern.finditer(text):
        if m.start() < pos:
            continue
        line_start = text.rfind("\n", 0, m.start()) + 1
        preprocessor = text[line_start:m.start()].lstrip().startswith("#")
        end = _value_end(text, m.end(), preprocessor)
        value = text[m.end():end].rstrip()
        if not value:
            continue
        out.append(text[pos:m.start()])
        out.append(f"PORT_IO_WRITE({m.group(1)}, {value})")
        pos = m.end() + len(value)
        report.append(f"{path}: PORT_IO_WRITE({m.group(1)})")
    out.append(text[pos:])
    return "".join(out)
