#!/usr/bin/env python3
"""Which DS module (main or an overlay) each decomp TU belongs to.

The DS runs a module's static initializers when the module starts: main's at boot, an
overlay's each time it is loaded (FS_StartOverlay walks the overlay's .ctor table). GCC
puts every TU's initializers in .init_array, which the Vita runs once, before main().
tools/ctor_launcher.sh renames each TU's .init_array to port_ctors_<module> using this
map, and the platform runs each list when the DS would (port/sdk/overlay.c).

    gen_modmap.py <decomp>/config/arm9 <out.txt>

Output lines: `<path relative to the decomp root> <module>`, module `main` or `ovNNN`.
ITCM and DTCM TUs count as main (they are autoloaded at boot).
"""
import glob
import os
import sys


def tus(delinks):
    with open(delinks) as f:
        for line in f:
            if line[:1] not in (" ", "\t", "\n", "") and line.rstrip().endswith(":"):
                yield line.rstrip()[:-1]


def main():
    config, out = sys.argv[1], sys.argv[2]
    rows = {}
    for path in [os.path.join(config, "delinks.txt"), os.path.join(config, "itcm", "delinks.txt"),
                 os.path.join(config, "dtcm", "delinks.txt")]:
        if os.path.exists(path):
            for tu in tus(path):
                rows.setdefault(tu, "main")
    for path in sorted(glob.glob(os.path.join(config, "overlays", "ov*", "delinks.txt"))):
        module = os.path.basename(os.path.dirname(path))
        for tu in tus(path):
            prev = rows.get(tu)
            if prev and prev != module:
                print(f"gen_modmap: {tu} is in {prev} and {module}; keeping {prev}", file=sys.stderr)
                continue
            rows[tu] = module
    text = "".join(f"{tu} {module}\n" for tu, module in sorted(rows.items()))
    old = open(out).read() if os.path.exists(out) else None
    if old != text:
        with open(out, "w", newline="\n") as f:
            f.write(text)
    print(f"gen_modmap: {len(rows)} TUs, {sum(1 for m in rows.values() if m != 'main')} in overlays")


if __name__ == "__main__":
    main()
