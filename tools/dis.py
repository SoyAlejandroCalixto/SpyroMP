"""Tiny MIPS R3000 disassembler for quick looks: python tools/dis.py <exe> <start> [count]"""
import struct, sys
R = "zero at v0 v1 a0 a1 a2 a3 t0 t1 t2 t3 t4 t5 t6 t7 s0 s1 s2 s3 s4 s5 s6 s7 t8 t9 k0 k1 gp sp fp ra".split()
I = {0x08: "addi", 0x09: "addiu", 0x0A: "slti", 0x0B: "sltiu", 0x0C: "andi", 0x0D: "ori", 0x0E: "xori",
     0x20: "lb", 0x21: "lh", 0x23: "lw", 0x24: "lbu", 0x25: "lhu", 0x28: "sb", 0x29: "sh", 0x2B: "sw",
     0x32: "lwc2", 0x3A: "swc2"}
S = {0x00: "sll", 0x02: "srl", 0x03: "sra", 0x04: "sllv", 0x06: "srlv", 0x08: "jr", 0x09: "jalr", 0x10: "mfhi",
     0x12: "mflo", 0x18: "mult", 0x19: "multu", 0x1A: "div", 0x1B: "divu", 0x20: "add", 0x21: "addu",
     0x22: "sub", 0x23: "subu", 0x24: "and", 0x25: "or", 0x26: "xor", 0x27: "nor", 0x2A: "slt", 0x2B: "sltu"}


def dis(pc, w):
    op, rs, rt, rd, sh, fn = w >> 26, (w >> 21) & 31, (w >> 16) & 31, (w >> 11) & 31, (w >> 6) & 31, w & 63
    imm = w & 0xFFFF
    simm = imm - 0x10000 if imm & 0x8000 else imm
    if w == 0:
        return "nop"
    if op == 0:
        n = S.get(fn, f"special{fn:#x}")
        if fn in (0, 2, 3):
            return f"{n} {R[rd]},{R[rt]},{sh}"
        if fn == 8:
            return f"jr {R[rs]}"
        if fn == 9:
            return f"jalr {R[rs]}"
        return f"{n} {R[rd]},{R[rs]},{R[rt]}"
    if op in (2, 3):
        return f"{'j' if op == 2 else 'jal'} {((pc & 0xF0000000) | ((w & 0x3FFFFFF) << 2)):#010x}"
    if op in (4, 5, 6, 7):
        n = {4: "beq", 5: "bne", 6: "blez", 7: "bgtz"}[op]
        return f"{n} {R[rs]},{R[rt]},{pc + 4 + simm * 4:#010x}"
    if op == 1:
        return f"{'bltz' if rt == 0 else 'bgez' if rt == 1 else 'regimm'} {R[rs]},{pc + 4 + simm * 4:#010x}"
    if op == 0x0F:
        return f"lui {R[rt]},{imm:#06x}"
    if op == 0x12:
        return f"cop2 {w & 0x1FFFFFF:#x}"
    if op in I:
        n = I[op]
        if op >= 0x20:
            return f"{n} {R[rt]},{simm}({R[rs]})"
        return f"{n} {R[rt]},{R[rs]},{simm if op in (8, 9, 10, 11) else imm:#x}"
    return f".word {w:#010x}"


if __name__ == "__main__":
    exe = open(sys.argv[1], "rb").read()
    load = struct.unpack_from("<I", exe, 0x18)[0]
    pc = int(sys.argv[2], 16)
    n = int(sys.argv[3]) if len(sys.argv) > 3 else 80
    for _ in range(n):
        w = struct.unpack_from("<I", exe, 0x800 + pc - load)[0]
        print(f"{pc:08x}: {w:08x}  {dis(pc, w)}")
        pc += 4
