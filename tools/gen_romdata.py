#!/usr/bin/env python3
"""Generate storage and load tables for the game data that exists only in the ROM.

Much of SM64DS's initialised data (.data, .rodata, overlay data) has no source in the decomp: the
decomp links those bytes from the delinked ROM. The Vita build has no ROM bytes, so this emits,
from the decomp's symbol and relocation tables only:

  * storage for every data/rodata/bss symbol the compiled game does not define, as zeroed .bss
    in runs that keep the DS layout (tables are walked across symbol boundaries, so neighbours
    stay neighbours). Names the game references are global; the rest get local labels.
  * port_romdata_runs: {dst, module, DS address, length} per run. At startup, and again whenever
    the DS would reload an overlay, port/romload.c copies those bytes from the owner's ROM, or
    zeroes a bss run.
  * port_romdata_fixups: {dst, value} per pointer inside the copied data (relocs.txt `load`
    entries). The value is a symbol reference, so the native linker resolves it to the native
    function or object. romload writes these after the copy.
  * port_romdata_modules: per module, its slices of both tables.

No Nintendo bytes are read or written here.

    gen_romdata.py --config <decomp>/config/arm9 --nm <nm -A output of the native objects>
                   --out <romdata.S> [--report <report.txt>]
"""
import argparse
import bisect
import collections
import glob
import os
import re

MAIN, ITCM, DTCM = 0x100, 0x101, 0x102
# mwcc runtime tables, meaningless to GCC code: never emitted unless the game names them.
RUNTIME_SECTIONS = {".ctor", ".exception", ".exceptix", ".init"}
DEFINED_TYPES = set("TDBRVWCGS")  # nm types that define a global symbol


class Module:
    def __init__(self, code, name, path):
        self.code, self.name, self.path = code, name, path
        self.sections = []  # (name, start, end, kind)
        self.syms = []  # Sym, sorted by address

    def section_at(self, addr):
        for sec in self.sections:
            if sec[1] <= addr < sec[2] or (sec[1] == addr == sec[2]):
                return sec
        return None


class Sym:
    __slots__ = ("name", "kind", "addr", "size", "local", "module", "section", "label", "emit", "glob")

    def __init__(self, name, kind, addr, local):
        self.name, self.kind, self.addr, self.local = name, kind, addr, local
        self.size, self.module, self.section, self.label = 0, None, None, None
        self.emit, self.glob = False, False


def load_modules(config):
    mods = [Module(MAIN, "main", config), Module(ITCM, "itcm", os.path.join(config, "itcm")),
            Module(DTCM, "dtcm", os.path.join(config, "dtcm"))]
    for path in sorted(glob.glob(os.path.join(config, "overlays", "ov*"))):
        mods.append(Module(int(os.path.basename(path)[2:]), os.path.basename(path), path))
    for mod in mods:
        with open(os.path.join(mod.path, "delinks.txt")) as f:
            for line in f:
                if "start:" not in line:  # the section table ends where the first TU begins
                    break
                parts = line.split()
                fields = dict(p.split(":", 1) for p in parts[1:])
                mod.sections.append((parts[0], int(fields["start"], 16), int(fields["end"], 16), fields["kind"]))
        with open(os.path.join(mod.path, "symbols.txt")) as f:
            for line in f:
                parts = line.split()
                if len(parts) < 3:
                    continue
                kind = parts[1].split(":", 1)[1]
                sym = Sym(parts[0], re.sub(r"\(.*", "", kind), int(parts[2].split(":", 1)[1], 16), "local" in parts[3:])
                m = re.search(r"size=0x([0-9a-f]+)", kind)
                if m:
                    sym.size = int(m.group(1), 16)
                sym.module = mod
                sym.section = mod.section_at(sym.addr)
                mod.syms.append(sym)
        mod.syms.sort(key=lambda s: s.addr)
        # Data sizes: up to the next symbol at a higher address, within the section.
        addrs = sorted({s.addr for s in mod.syms})
        nxt = {a: b for a, b in zip(addrs, addrs[1:])}
        for sym in mod.syms:
            if sym.kind in ("data", "bss") and sym.section and not sym.size:
                sym.size = min(nxt.get(sym.addr, sym.section[2]), sym.section[2]) - sym.addr
    return mods


# Pointers the decomp's relocs.txt leaves out, per module code: (from, to, module spec).
# The actor profile table (ARM9 0x02090864, 4 bytes per actor ID) points at four overlay profiles whose
# addresses other overlays also use (e.g. overlay-79 bss). The decomp dropped those rows as overlay-ambiguous (its daBtn_c manifest,
# phantom symbols data_ov079_02128174/02128290), so the words stayed DS addresses and spawning the castle 1F's
# picture gate (actor 0x133) crashed on entering the castle. Only the named overlay spawns each actor.
EXTRA_RELOCS = {
    MAIN: [
        (0x02090880, 0x0211c788, "overlay(75)"),  # actor 0x007 -> g_profile_RESULT
        (0x0209092c, 0x021147c4, "overlay(15)"),  # actor 0x032 -> g_profile_BK_UKISIMA
        (0x02090b68, 0x02128174, "overlay(80)"),  # actor 0x0c1 -> g_profile_BATTA_BLOCK
        (0x02090d30, 0x02128290, "overlay(80)"),  # actor 0x133 -> g_profile_PICTURE_GATE
    ],
}


def load_relocs(mod):
    seen = set()
    with open(os.path.join(mod.path, "relocs.txt")) as f:
        for line in f:
            fields = dict(p.split(":", 1) for p in line.split())
            if fields.get("kind") == "load":
                seen.add(int(fields["from"], 16))
                yield int(fields["from"], 16), int(fields["to"], 16), fields["module"]
    for frm, to, spec in EXTRA_RELOCS.get(mod.code, []):
        if frm not in seen:  # the decomp may restore the row itself
            yield frm, to, spec


def read_nm(path):
    """nm -A -S output -> (defined names, undefined names, {defined data name: size})."""
    defined, undefined, sizes = set(), set(), {}
    with open(path) as f:
        for line in f:
            parts = line.split()
            if len(parts) >= 2 and parts[-2] == "U":
                undefined.add(parts[-1])
            elif len(parts) >= 3 and parts[-2] in DEFINED_TYPES:
                defined.add(parts[-1])
                if len(parts) >= 4 and parts[-2] in "DBRVGS" and re.fullmatch(r"[0-9a-f]+", parts[-3]):
                    sizes[parts[-1]] = max(sizes.get(parts[-1], 0), int(parts[-3], 16))
    return defined, undefined - defined, sizes


def asm_name(name):
    return name if re.fullmatch(r"[A-Za-z_.][A-Za-z0-9_.$]*", name) else '"' + name.replace('"', '\\"') + '"'


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--config", required=True)
    ap.add_argument("--nm", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--report")
    ap.add_argument("--ld", required=True, help="linker script for the ROM names inside native objects")
    args = ap.parse_args()

    mods = load_modules(args.config)
    by_code = {m.code: m for m in mods}
    defined, undefined, native_sizes = read_nm(args.nm)
    by_name = collections.defaultdict(list)
    for mod in mods:
        for sym in mod.syms:
            by_name[sym.name].append(sym)

    report = []
    # 0. ROM names inside an object the game defines natively: the DS symbol table splits some objects into fields
    #    (data_0209f498, the controller records, and data_0209f4a0, their stick magnitude at +8), and code that
    #    names a field must reach the native object, not storage of its own that nothing writes.
    inner = {}  # Sym -> (native name, offset)
    for mod in mods:
        addrs = [s.addr for s in mod.syms]
        for nat in mod.syms:
            if nat.kind not in ("data", "bss") or nat.name not in native_sizes or nat.name.startswith(("_ZT", "_ZGV")):
                continue  # vtables, typeinfo and guards have GCC's layout, not mwcc's
            end = nat.addr + native_sizes[nat.name]
            for s in mod.syms[bisect.bisect_left(addrs, nat.addr):bisect.bisect_left(addrs, end)]:
                if s is nat or s.name in defined or s.kind not in ("data", "bss") or s in inner:
                    continue
                if not s.section or not nat.section or s.section[0] != nat.section[0]:
                    continue
                inner[s] = (nat.name, s.addr - nat.addr)
    for s, (nat, off) in sorted(inner.items(), key=lambda kv: (kv[0].module.code, kv[0].addr)):
        if s.name in undefined:
            report.append(f"{s.name} ({s.module.name}) is {nat}+{off:#x}, defined natively")
    # 1. Every ROM-only data/bss symbol in a data section, plus any data symbol the game
    #    references by name wherever it lives.
    for mod in mods:
        for sym in mod.syms:
            if sym.kind not in ("data", "bss") or sym.name in defined or sym in inner or not sym.section or sym.size <= 0:
                continue
            if (sym.section[3] != "code" and sym.section[0] not in RUNTIME_SECTIONS) or sym.name in undefined:
                sym.emit = True
    unresolved_names = collections.Counter()
    for name in sorted(undefined):
        cands = [s for s in by_name.get(name, []) if s.emit]
        if len(cands) > 1:
            report.append(f"name {name} is ROM data in {len(cands)} modules; the first ({cands[0].module.name}) is used")
        if cands:
            cands[0].glob = True

    # 2. Pointers inside emitted data.
    def resolve(to, spec):
        """-> (target, None); ({overlay: target}, None) for a pointer whose target depends on which
        overlay is loaded; or (None, reason)."""
        if spec in ("main", "itcm", "dtcm"):
            return resolve_in(by_code[{"main": MAIN, "itcm": ITCM, "dtcm": DTCM}[spec]], to)
        if spec.startswith("overlay("):
            return resolve_in(by_code[int(spec[8:-1])], to)
        if spec.startswith("overlays("):
            # Several overlays load at this address. Level overlays link the same actor TUs at the
            # same place, so the candidates are one native object seen from different overlays.
            # When the overlays have their own copies (ROM-only data), the DS pointer means "this
            # object in whichever of them is loaded": each overlay sets it on load.
            per, whys = {}, []
            for code in spec[9:-1].split(","):
                target, why = resolve_in(by_code[int(code)], to)
                if target:
                    per[int(code)] = target
                else:
                    whys.append(why)
            if len(set(per.values())) == 1 and not whys:
                return next(iter(per.values())), None
            if per:
                return per, None
            return None, f"ambiguous target {spec}: {whys[:2]}"
        return None, f"unrelocatable target {spec}"

    def resolve_in(mod, to):
        best = None
        for sym in mod.syms:  # nearest symbol at or below `to`, preferring data in the same section
            if sym.addr <= to and sym.kind != "label":
                if best is None or sym.addr > best.addr or (sym.addr == best.addr and sym.emit):
                    best = sym
            elif sym.addr > to:
                break
        if best is None:
            return None, f"no symbol at {to:#x} in {mod.name}"
        addend = to - best.addr
        if best in inner:
            nat, off = inner[best]
            return (asm_name(nat), off + addend), None
        if best.kind == "function":
            if addend not in (0, 1):
                return None, f"pointer into the middle of function {best.name}+{addend:#x}"
            if best.name not in defined:
                return None, f"function {best.name} is not defined natively"
            return (asm_name(best.name), 0), None
        if best.emit:
            return (best.label, addend), None
        if best.name in defined:
            return (asm_name(best.name), addend), None
        return None, f"data {best.name} ({best.section[0] if best.section else '?'}) has no native storage"

    for mod in mods:
        for sym in mod.syms:
            if sym.emit:
                sym.label = f".Lr_{mod.code:x}_{sym.addr:08x}"

    fixups = collections.defaultdict(list)  # module code -> [(dst label expr, value expr)]
    load_fixups = collections.defaultdict(list)  # overlay -> pointers elsewhere it sets on load
    emitted_ranges = {}
    for mod in mods:
        spans = [(s.addr, s.addr + s.size, s) for s in mod.syms if s.emit]
        emitted_ranges[mod.code] = spans
    problems = collections.Counter()

    def is_function(to, spec):
        codes = {"main": [MAIN], "itcm": [ITCM], "dtcm": [DTCM]}.get(spec)
        if codes is None and spec.startswith("overlay"):
            codes = [int(c) for c in spec[spec.index("(") + 1:-1].split(",")]
        for code in codes or []:
            best = None
            for sym in by_code[code].syms:
                if sym.addr > to:
                    break
                if sym.kind != "label":
                    best = sym
            if best and best.kind == "function" and to - best.addr in (0, 1):
                return True
        return False

    # The decomp's relocs.txt also marks words that only look like pointers: bytes of an LZ stream, an image or a
    # halfword table that happen to read 0x02xxxxxx (the boot logo's tiles, data_020918c4+0x220 -> 0x0212ffff).
    # Writing a native address there corrupts the data. A real data pointer aims at a function or an aligned object;
    # a blob holding one that aims at an odd non-function address is opaque data, so none of its "pointers" apply.
    opaque = set()
    for mod in mods:
        spans = emitted_ranges[mod.code]
        starts = [a for a, _, _ in spans]
        for frm, to, spec in load_relocs(mod):
            i = bisect.bisect_right(starts, frm) - 1
            if i >= 0 and spans[i][0] <= frm < spans[i][1] and to & 3 and not is_function(to, spec):
                opaque.add(spans[i][2])
    for sym in sorted(opaque, key=lambda s: (s.module.code if s.module else 0, s.addr)):
        report.append(f"{sym.name}: opaque data (holds a word that reads as an unaligned data pointer); "
                      "its relocations are not applied")

    for mod in mods:
        spans = emitted_ranges[mod.code]
        starts = [a for a, _, _ in spans]
        for frm, to, spec in load_relocs(mod):
            i = bisect.bisect_right(starts, frm) - 1
            if i < 0 or not (spans[i][0] <= frm < spans[i][1]):
                continue
            sym = spans[i][2]
            if sym.section and sym.section[3] == "bss":
                continue
            if sym in opaque:
                problems["opaque data"] += 1
                continue
            target, why = resolve(to, spec)
            if target is None:
                problems[why.split(" ")[0] + " " + why.split(" ")[1]] += 1
                report.append(f"{mod.name} {sym.name}+{frm - sym.addr:#x} -> {to:#x}: {why}; left as the ROM value")
                continue
            dst = f"{sym.label}+{frm - sym.addr:#x}"
            if isinstance(target, dict):
                for code, t in target.items():
                    load_fixups[code].append((dst, t[0] if not t[1] else f"{t[0]}+{t[1]:#x}"))
            else:
                fixups[mod.code].append((dst, target[0] if not target[1] else f"{target[0]}+{target[1]:#x}"))

    # 3. Write the assembly.
    out = ["/* GENERATED by tools/gen_romdata.py from the decomp's symbol tables. Do not edit. */",
           "\t.syntax unified", ""]
    runs = collections.defaultdict(list)  # module -> [(start label, ds addr, len, bss)]
    out.append('\t.section .bss.port_romdata,"aw",%nobits')
    nbytes = 0
    defined_labels = set()
    for mod in mods:
        prev_end, cur = None, None
        for sym in mod.syms:
            if not sym.emit:
                continue
            bss = sym.section[3] == "bss"
            if cur is not None and cur[1] <= sym.addr < prev_end:
                # Storage already emitted: a symbol at the same address in a neighbouring section
                # (an empty .data's end is .bss's start). It names the bytes that are there.
                if sym.label not in defined_labels:
                    out.append(f"\t.set {sym.label}, {cur[0]}+{sym.addr - cur[1]:#x}")
                    defined_labels.add(sym.label)
                if sym.glob:
                    out.append(f"\t.global {asm_name(sym.name)}")
                    out.append(f"\t.type {asm_name(sym.name)}, %object")
                    out.append(f"\t.set {asm_name(sym.name)}, {sym.label}")
                end = sym.addr + sym.size
                if end > prev_end:
                    out.append(f"\t.space {end - prev_end}")
                    nbytes += end - prev_end
                    prev_end = end
                    cur[2] = prev_end - cur[1]
                continue
            if cur is None or sym.addr != prev_end or cur[3] != bss:
                if cur is not None:
                    runs[mod.code].append(cur)
                out.append("\t.balign 32")
                if sym.addr % 32:
                    out.append(f"\t.space {sym.addr % 32}")
                cur = [sym.label, sym.addr, 0, bss]
                prev_end = sym.addr
            if sym.addr > prev_end:  # never: runs are contiguous by construction
                raise SystemExit("internal: gap in run")
            out.append(f"{sym.label}:")
            defined_labels.add(sym.label)
            if sym.glob:
                out.append(f"\t.global {asm_name(sym.name)}")
                out.append(f"\t.type {asm_name(sym.name)}, %object")
                out.append(f"\t.size {asm_name(sym.name)}, {sym.size}")
                out.append(f"{asm_name(sym.name)}:")
            # Symbols sharing an address: only the last one at that address carries the bytes.
            end = sym.addr + sym.size
            if end > prev_end:
                out.append(f"\t.space {end - prev_end}")
                nbytes += end - prev_end
                prev_end = end
            cur[2] = prev_end - cur[1]
        if cur is not None:
            runs[mod.code].append(cur)

    # GAS cannot define a global as an undefined symbol plus an offset: the linker assigns these (--ld). By default ld
    # makes `sym + off` outside SECTIONS an absolute symbol, and vita-elf-create leaves references to absolute symbols
    # at their link address; SANE_EXPR keeps it relative to sym's section, so the module relocation applies.
    aliased, ld = set(), ["/* GENERATED by tools/gen_romdata.py: ROM names inside native objects. Do not edit. */",
                          'LD_FEATURE("SANE_EXPR")']
    for s, (nat, off) in sorted(inner.items(), key=lambda kv: (kv[0].module.code, kv[0].addr)):
        if s.name in undefined and s.name not in aliased and not any(c.emit for c in by_name[s.name]):
            ld.append(f"PROVIDE({s.name} = {nat} + {off:#x});")
            aliased.add(s.name)
    with open(args.ld, "w", newline="\n") as f:
        f.write("\n".join(ld) + "\n")

    out += ["", '\t.section .data.rel.ro.port_romdata,"aw"', "\t.balign 4"]
    out.append("\t.global port_romdata_runs")
    out.append("port_romdata_runs:")
    mod_rows, nruns, nfix = [], 0, 0
    for mod in mods:
        first = nruns
        for label, addr, length, bss in runs[mod.code]:
            out.append(f"\t.word {label}, {mod.code:#x}, {addr:#010x}, {length | (0x80000000 if bss else 0):#x}")
            nruns += 1
        mod_rows.append([mod.code, first, nruns - first])
    out.append("\t.global port_romdata_fixups")
    out.append("port_romdata_fixups:")
    for row in mod_rows:
        first = nfix
        for dst, val in fixups[row[0]]:
            out.append(f"\t.word {dst}, {val}")
            nfix += 1
        row += [first, nfix - first]
    out.append("	.global port_romdata_load_fixups")
    out.append("port_romdata_load_fixups:")
    nload = 0
    for row in mod_rows:
        first = nload
        for dst, val in load_fixups[row[0]]:
            out.append(f"	.word {dst}, {val}")
            nload += 1
        row += [first, nload - first]
    out.append("\t.global port_romdata_modules")
    out.append("port_romdata_modules:")
    for row in mod_rows:
        out.append("\t.word " + ", ".join(f"{v:#x}" for v in row))
    out.append("\t.global port_romdata_module_count")
    out.append("port_romdata_module_count:")
    out.append(f"\t.word {len(mod_rows)}")
    out.append("")
    with open(args.out, "w", newline="\n") as f:
        f.write("\n".join(out))

    missing = sorted(n for n in undefined if n not in aliased and not any(s.glob for s in by_name.get(n, [])))
    summary = [f"{len(aliased)} names alias into native objects",
               f"storage {nbytes} bytes in {nruns} runs; {nfix} pointer fixups, {nload} set on overlay load; "
               f"{sum(1 for m in mods for s in m.syms if s.glob)} global names",
               "unresolved pointers: " + ", ".join(f"{k} x{v}" for k, v in problems.most_common())]
    print("gen_romdata: " + "\n  ".join(summary))
    if args.report:
        with open(args.report, "w") as f:
            f.write("\n".join(summary) + "\n\n")
            f.write("\n".join(report) + "\n\nStill undefined after romdata:\n")
            for n in missing:
                kinds = sorted({s.kind for s in by_name.get(n, [])}) or ["(not in symbols.txt)"]
                f.write(f"{n}\t{','.join(kinds)}\n")


if __name__ == "__main__":
    main()
