"""scripts/dev/read-ram.py - read the PSX RAM of a running SpyroMP2.exe.

Read only: opens the process with query + read rights and copies the 2 MB
guest RAM, found by the game's "Exit Level" / "Save Game" strings at
0x800102F0. Nothing is written and no input is sent, so it is safe on the
user's own game while they play.

  python scripts/dev/read-ram.py [out.bin]         dump the RAM (default .ignore/ram.bin)
  python scripts/dev/read-ram.py --near [n]        list the n mobys closest to Spyro

Windows only (ctypes, kernel32). The process holds more than one copy of the
RAM (the live one and staged views); the first match can be a stale
view. Read twice and check that something changes before trusting it.
"""
import ctypes
import ctypes.wintypes as W
import struct
import subprocess
import sys

SIG = b"Exit Level\x00\x00Save Game"
SIG_AT = 0x102F0


class MBI(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p),
                ("AllocationProtect", W.DWORD), ("PartitionId", W.WORD), ("RegionSize", ctypes.c_size_t),
                ("State", W.DWORD), ("Protect", W.DWORD), ("Type", W.DWORD)]


def find_pid():
    out = subprocess.check_output('tasklist /FI "IMAGENAME eq SpyroMP2.exe" /FO CSV /NH', shell=True).decode()
    for line in out.splitlines():
        if "SpyroMP2" in line:
            return int(line.split('","')[1])
    sys.exit("SpyroMP2.exe is not running")


def read_ram():
    k = ctypes.windll.kernel32
    h = k.OpenProcess(0x0410, False, find_pid())   # QUERY_INFORMATION | VM_READ
    mbi, addr = MBI(), 0
    while k.VirtualQueryEx(h, ctypes.c_void_p(addr), ctypes.byref(mbi), ctypes.sizeof(mbi)):
        base, size = mbi.BaseAddress or 0, mbi.RegionSize
        if mbi.State == 0x1000 and mbi.Protect in (0x04, 0x08, 0x40) and size >= 0x200000:
            buf, n = ctypes.create_string_buffer(size), ctypes.c_size_t()
            if k.ReadProcessMemory(h, ctypes.c_void_p(base), buf, size, ctypes.byref(n)):
                i = buf.raw[:n.value].find(SIG)
                if i >= SIG_AT:
                    ram, n = ctypes.create_string_buffer(0x200000), ctypes.c_size_t()
                    k.ReadProcessMemory(h, ctypes.c_void_p(base + i - SIG_AT), ram, 0x200000, ctypes.byref(n))
                    return ram.raw
        addr = base + size
    sys.exit("PSX RAM not found")


def near(r, count):
    w = lambda a: struct.unpack_from("<I", r, a & 0x1FFFFF)[0]
    s = lambda a: struct.unpack_from("<i", r, a & 0x1FFFFF)[0]
    b = lambda a: r[a & 0x1FFFFF]
    base = w(0x80066F14)
    fixed = (w(0x800670BC) - base) // 0x58
    sx, sy, sz = s(0x80069FF0), s(0x80069FF4), s(0x80069FF8)
    print("state %d level %d spyro %d,%d,%d fixed mobys %d" % (w(0x800681C8), w(0x80066F90), sx, sy, sz, fixed))
    rows = []
    for i in range(512):
        m = base + i * 0x58
        if b(m + 0x48) == 0xFF:
            break
        x, y, z = s(m + 0xC), s(m + 0x10), s(m + 0x14)
        d = ((x - sx) ** 2 + (y - sy) ** 2 + (z - sz) ** 2) ** 0.5
        rows.append((d, i, w(m + 0x34) >> 16, b(m + 0x48), b(m + 0x3A), x, y, z))
    for row in sorted(rows)[:count]:
        print("%6d  index %-3d type %-4d +48=%02x parent %-3d at %d,%d,%d" % row)


if __name__ == "__main__":
    ram = read_ram()
    if len(sys.argv) > 1 and sys.argv[1] == "--near":
        near(ram, int(sys.argv[2]) if len(sys.argv) > 2 else 15)
    else:
        out = sys.argv[1] if len(sys.argv) > 1 else ".ignore/ram.bin"
        open(out, "wb").write(ram)
        print("wrote", out)
