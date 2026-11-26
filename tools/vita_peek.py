#!/usr/bin/env python3
"""Hex-dump memory from a Vita core dump: vita_peek.py <core> <addr> [bytes] ..."""
import struct
import sys

sys.path.insert(0, __import__("os").path.dirname(__file__))
from vita_core import read_core  # noqa: E402

notes, loads = read_core(sys.argv[1])
args = sys.argv[2:]
i = 0
while i < len(args):
    addr = int(args[i], 0)
    n = int(args[i + 1], 0) if i + 1 < len(args) and not args[i + 1].startswith("0x8") else 64
    i += 2 if i + 1 < len(args) and not args[i + 1].startswith("0x8") else 1
    data = b""
    for va, d in loads:
        if va <= addr < va + len(d):
            data = d[addr - va:addr - va + n]
    print(f"== {addr:#010x}" + ("" if data else " (not in the dump)"))
    for o in range(0, len(data), 16):
        words = " ".join(f"{w:08x}" for w in struct.unpack_from(f"<{len(data[o:o+16]) // 4}I", data, o))
        print(f"  {addr + o:#010x}: {words}")
