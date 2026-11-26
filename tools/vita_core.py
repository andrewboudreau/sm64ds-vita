#!/usr/bin/env python3
"""Summarise a Vita crash dump (ux0:data/psp2core-*.psp2dmp): each thread's stop reason, registers and
a stack scan, with addresses in our module turned into ELF addresses for addr2line.

    vita_core.py <core.psp2dmp> [--elf build/vita/sm64ds] [--all] [--module sm64ds] [--words 64]

Prints `ELF 0x...` next to every value that lands in the module's text segment. With --elf, names them
too (arm-vita-eabi-addr2line, in the SDK container). Registers and stacks are printed for the threads that
stopped on a fault, or for every thread with --all (a deliberate dump of a hung game).
The note layout follows xyzz/vita-parse-core. Standard library only.
"""
import argparse
import gzip
import struct
import subprocess

STOP = {0: "", 0x30002: "undefined instruction", 0x30003: "prefetch abort", 0x30004: "data abort",
        0x60080: "division by zero"}


def u32(b, o):
    return struct.unpack_from("<I", b, o)[0]


def cstr(b, o):
    return b[o:b.index(b"\0", o)].decode("latin-1")


def read_core(path):
    raw = open(path, "rb").read()
    if raw[:2] == b"\x1f\x8b":
        raw = gzip.decompress(raw)
    assert raw[:4] == b"\x7fELF", "not an ELF core"
    phoff, = struct.unpack_from("<I", raw, 0x1c)
    phentsize, phnum = struct.unpack_from("<HH", raw, 0x2a)
    notes, loads = {}, []
    for i in range(phnum):
        p_type, p_off, p_vaddr, _, p_filesz = struct.unpack_from("<IIIII", raw, phoff + i * phentsize)
        if p_type == 4:  # PT_NOTE
            o, end = p_off, p_off + p_filesz
            while o < end:
                namesz, descsz, _ = struct.unpack_from("<III", raw, o)
                name = raw[o + 12:o + 12 + namesz].rstrip(b"\0").decode()
                d = o + 12 + ((namesz + 3) & ~3)
                notes[name] = raw[d:d + descsz]
                o = d + ((descsz + 3) & ~3)
        elif p_type == 1:  # PT_LOAD
            loads.append((p_vaddr, raw[p_off:p_off + p_filesz]))
    return notes, loads


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("core")
    ap.add_argument("--module", default="sm64ds")
    ap.add_argument("--elf-base", type=lambda s: int(s, 0), default=0x81000000, help="the ELF text segment address")
    ap.add_argument("--words", type=int, default=64)
    ap.add_argument("--elf", help="symbolize with arm-vita-eabi-addr2line against this ELF")
    ap.add_argument("--all", action="store_true", help="registers and stack of every thread")
    args = ap.parse_args()
    notes, loads = read_core(args.core)

    modules = []
    d = notes["MODULE_INFO"]
    off = 8
    for _ in range(u32(d, 4)):
        name, nsegs = cstr(d, off + 0x24), u32(d, off + 0x4c)
        off += 0x50
        segs = [(u32(d, off + i * 0x14 + 4), u32(d, off + i * 0x14 + 8), u32(d, off + i * 0x14 + 12))
                for i in range(nsegs)]
        off += nsegs * 0x14 + 0x10
        modules.append((name, segs))
    for n, s in modules:
        print(f"module {n}: " + " ".join(f"0x{st:08x}+0x{sz:x}" for _, st, sz in s))
    text = next(s[0] for n, s in modules if n == args.module)
    text_start, text_size = text[1], text[2]

    names = {}

    def symbol(elf_addr):
        if args.elf and elf_addr not in names:
            out = subprocess.run(["arm-vita-eabi-addr2line", "-fiCe", args.elf, hex(elf_addr)],
                                 capture_output=True, text=True).stdout.splitlines()
            names[elf_addr] = " <- ".join(out[i] for i in range(0, len(out), 2))
        return names.get(elf_addr, "")

    def where(v):
        if text_start <= v < text_start + text_size:
            e = v - text_start + args.elf_base
            return f"ELF 0x{e:08x} {symbol(e)}".rstrip()
        for n, segs in modules:
            for _, start, size in segs:
                if start <= v < start + size:
                    return f"{n}+0x{v - start:x}"
        return ""

    def mem(addr, n):
        for va, data in loads:
            if va <= addr < va + len(data):
                return data[addr - va:addr - va + n]
        return b""

    threads = {}
    d = notes["THREAD_INFO"]
    off = 8
    for _ in range(u32(d, 4)):
        sz = u32(d, off)
        t = d[off:off + sz]
        threads[u32(t, 4)] = (cstr(t, 8), u32(t, 0x74), struct.unpack_from("<H", t, 0x30)[0], u32(t, 0x9c))
        off += sz
    regs = {}
    d = notes["THREAD_REG_INFO"]
    off = 8
    for _ in range(u32(d, 4)):
        sz = u32(d, off)
        regs[u32(d, off + 4)] = [u32(d, off + 8 + 4 * i) for i in range(16)]
        off += sz

    print(f"{args.module} text: 0x{text_start:08x} size 0x{text_size:x} (ELF base 0x{args.elf_base:08x})")
    for tid, (name, stop, status, pc) in sorted(threads.items(), key=lambda kv: kv[1][1] == 0):
        r = regs.get(tid)
        print(f"\n== {name} tid 0x{tid:x} status {status} stop 0x{stop:x} {STOP.get(stop, '?')}  pc 0x{pc:08x} {where(pc)}")
        if not r or not (stop or args.all):
            continue
        for i in range(16):
            print(f"  r{i:<2} 0x{r[i]:08x} {where(r[i])}")
        stack = mem(r[13], args.words * 4)
        for i in range(len(stack) // 4):
            v = u32(stack, i * 4)
            w = where(v)
            if w.startswith("ELF"):
                print(f"  sp+0x{i * 4:03x} 0x{v:08x} {w}")


if __name__ == "__main__":
    main()
