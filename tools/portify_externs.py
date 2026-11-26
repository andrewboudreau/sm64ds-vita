"""Block-scope `extern` aliasing for portify.py.

mwcc accepts block-scope `extern` redeclarations whose types disagree with each other or with the
file-scope declaration. The decomp uses that to view one ROM symbol through several types. GCC
rejects it. Each such declaration becomes a uniquely named local alias for the same linker symbol:

    extern char *gCamera;   ->   extern char *gCamera__p7 __asm__("gCamera");

and the name is renamed in the rest of that block. Only names with conflicting views are touched.
Global-namespace variables are not mangled, so the asm label is the symbol's real name.
"""
import re

COMMENT_OR_STRING = re.compile(r'//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])*\'', re.S)
BLOCK_EXTERN = re.compile(
    r'^([ \t]+)extern[ \t]+(?!")((?:[A-Za-z_][\w:<>]*[ \t]+)*?[A-Za-z_][\w:<>]*)([ \t*&]*?)[ \t]*'
    r'\b([A-Za-z_]\w*)[ \t]*((?:\[[^\]\n]*\][ \t]*)*);', re.M)


def mask_text(text):
    """Same length as text, with comments and string/char literal contents blanked (quotes kept)."""
    def blank(m):
        t = m.group(0)
        if t[0] in "\"'":
            return t[0] + " " * (len(t) - 2) + t[-1]
        return re.sub(r"[^\n]", " ", t)
    return COMMENT_OR_STRING.sub(blank, text)


def code_blocks(masked):
    """[(open, close)] for every brace block that is code (not extern "C", namespace or a type body)."""
    blocks, stack = [], []
    for m in re.finditer(r"[{}]", masked):
        if m.group(0) == "{":
            before = masked[max(0, m.start() - 200):m.start()]
            if re.search(r'extern\s*"\s*"\s*$|namespace\s*\w*\s*$', before):
                kind = "open"
            elif re.search(r"\b(?:struct|class|union|enum)\b[^;{}()]*$|=\s*$", before):
                kind = "type"
            else:
                kind = "code"
            stack.append((m.start(), kind))
        elif stack:
            start, kind = stack.pop()
            if kind == "code":
                blocks.append((start, m.start()))
    return blocks


def norm(t):
    t = re.sub(r"\s+", " ", t.strip())
    t = re.sub(r"\s*([*&\[\]])\s*", r"\1", t)
    t = re.sub(r"^(?:(?:const|volatile|struct) )+", "", t)
    return re.sub(r"\[[^\]]*\]", "[]", t, count=1)  # `T x[]` and `T x[3]` are the same object


def file_scope_types(masked, name):
    """Types of file-scope declarations/definitions of name (lines starting in column 0)."""
    out = set()
    pat = re.compile(r"^(?![ \t#/*}])(?:extern[ \t]+)?(?:\"[^\"\n]*\"[ \t]+)?([^;{}()\n=]*?)\b"
                     + re.escape(name) + r"\b[ \t]*((?:\[[^\]\n]*\][ \t]*)*)[;=(]", re.M)
    for m in pat.finditer(masked):
        if m.group(1).strip():
            out.add(norm(m.group(1) + m.group(2)))
    return out


def alias_block_externs(text):
    """Returns (new text, sorted list of aliased names)."""
    masked = mask_text(text)
    decls, blocks = [], None
    for m in BLOCK_EXTERN.finditer(masked):
        if blocks is None:
            blocks = code_blocks(masked)
        enclosing = [b for b in blocks if b[0] < m.start() < b[1]]
        if not enclosing:
            continue
        inner = max(enclosing, key=lambda b: b[0])
        decls.append({"m": m, "name": m.group(4), "type": norm(m.group(2) + m.group(3) + m.group(5)),
                      "end": inner[1]})
    if not decls:
        return text, []
    by_name = {}
    for d in decls:
        by_name.setdefault(d["name"], []).append(d)
    chosen = set()
    for name, ds in by_name.items():
        types = {d["type"] for d in ds} | file_scope_types(masked, name)
        if len(types) > 1:
            chosen.add(name)
    if not chosen:
        return text, []
    edits, counter = [], 0
    for name in sorted(chosen):
        ds = sorted(by_name[name], key=lambda d: d["m"].start())
        for d in ds:
            counter += 1
            d["alias"] = f"{name}__p{counter}"
            m = d["m"]
            stars = m.group(3).strip()
            edits.append((m.start(), m.end(),
                          f'{m.group(1)}extern {m.group(2)} {stars}{d["alias"]}{m.group(5)} __asm__("{name}");'))
        for occ in re.finditer(r"(?<![\w.>:])" + re.escape(name) + r"\b", masked):
            if any(d["m"].start() <= occ.start() < d["m"].end() for d in ds):
                continue
            owner = None
            for d in ds:
                if d["m"].end() <= occ.start() < d["end"]:
                    owner = d  # the latest declaration in scope wins
            if owner:
                edits.append((occ.start(), occ.end(), owner["alias"]))
    for start, end, rep in sorted(edits, key=lambda e: e[0], reverse=True):
        text = text[:start] + rep + text[end:]
    return text, sorted(chosen)


def extern_c_blocks(masked):
    """[(open, close)] of every `extern "C" { ... }` block."""
    out, stack = [], []
    for m in re.finditer(r"[{}]", masked):
        if m.group(0) == "{":
            before = masked[max(0, m.start() - 40):m.start()]
            stack.append((m.start(), bool(re.search(r'extern\s*"\s"\s*$', before))))
        elif stack:
            start, is_c = stack.pop()
            if is_c:
                out.append((start, m.start()))
    return out


def give_cxx_linkage(text, names):
    """Column-0 declarations of names inside extern "C" blocks, or after `extern "C"`, get C++ linkage."""
    masked = mask_text(text)
    blocks = extern_c_blocks(masked)
    edits = []
    for name in names:
        pat = re.compile(r'^(extern[ \t]+"[ C]"[ \t]+|extern[ \t]+)?(?=[A-Za-z_][^;{}=\n]*?\b' + re.escape(name) + r'\b[ \t]*[\[(;=])', re.M)
        for m in pat.finditer(masked):
            if m.group(1) and '"' in m.group(1):
                edits.append((m.start(), m.end(1), 'extern "C++" '))
            elif any(b[0] < m.start() < b[1] for b in blocks):
                edits.append((m.start(), m.end(1) if m.group(1) else m.start(), 'extern "C++" '))
    for start, end, rep in sorted(edits, reverse=True):
        text = text[:start] + rep + text[end:]
    return text, len(edits)


def strip_asm_statements(text):
    """mwcc `asm { ... }` statements inside C/C++ functions -> a call that traps if ever reached.

    They are CPU-mode, CP15 and exception primitives. The platform layer provides the SDK functions
    that use them, so these copies are excluded from the link or never run."""
    masked = mask_text(text)
    edits = []
    for m in re.finditer(r"\basm\s*\{", masked):
        depth, i = 0, m.end() - 1
        while i < len(masked):
            if masked[i] == "{":
                depth += 1
            elif masked[i] == "}":
                depth -= 1
                if depth == 0:
                    break
            i += 1
        edits.append((m.start(), i + 1))
    for start, end in reversed(edits):
        text = text[:start] + "PORT_ASM_REMOVED(); /* PORT: mwcc asm block removed */" + text[end:]
    return text, len(edits)
