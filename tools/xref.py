"""Minimal MIPS xref scanner for a PS-X EXE: which functions touch an address range.

    python tools/xref.py <SCUS exe> <seeds/ghidra_funcs.txt> <lo> <hi>
"""
import bisect, re, struct, sys
from collections import defaultdict

exe = open(sys.argv[1], "rb").read()
load = struct.unpack_from("<I", exe, 0x18)[0]
text = exe[0x800:]
funcs = sorted({int(m, 16) for m in re.findall(r"0x8[0-9A-Fa-f]{7}", open(sys.argv[2]).read())})
lo, hi = int(sys.argv[3], 16), int(sys.argv[4], 16)

def fn_of(pc):
    i = bisect.bisect_right(funcs, pc) - 1
    return funcs[i] if i >= 0 else 0

refs = defaultdict(set)
calls = defaultdict(set)
lui = {}
for off in range(0, len(text) - 3, 4):
    pc = load + off
    if pc in funcs:
        lui = {}
    w = struct.unpack_from("<I", text, off)[0]
    op, rs, rt, imm = w >> 26, (w >> 21) & 31, (w >> 16) & 31, w & 0xFFFF
    simm = imm - 0x10000 if imm & 0x8000 else imm
    if op == 0x0F:
        lui[rt] = imm << 16
        continue
    if op == 0x03:
        calls[fn_of(pc)].add(((pc & 0xF0000000) | ((w & 0x3FFFFFF) << 2)))
    if rs in lui and op in (0x09, 0x20, 0x21, 0x23, 0x24, 0x25, 0x28, 0x29, 0x2B, 0x22, 0x26, 0x2A, 0x2E):
        a = (lui[rs] + simm) & 0xFFFFFFFF
        if lo <= a < hi:
            refs[fn_of(pc)].add((pc, a, "w" if op >= 0x28 else ("a" if op == 0x09 else "r")))
    if op in (0x09, 0x0F, 0x20, 0x21, 0x23, 0x24, 0x25, 0x22, 0x26, 0x0D, 0x0C) and rt in lui:
        if op != 0x0F:
            lui.pop(rt, None)

for f in sorted(refs, key=lambda f: -len(refs[f])):
    rs = sorted(refs[f], key=lambda r: r[1])
    s = " ".join(f"{a - lo:+#x}{k}" for _, a, k in rs[:14])
    print(f"func {f:#010x} refs={len(rs):3d} calls={len(calls[f]):3d}  {s}")
