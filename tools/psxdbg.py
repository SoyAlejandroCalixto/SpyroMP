"""Tiny client for the PSXRecomp runtime debug server (newline JSON over TCP).

    from psxdbg import Dbg
    d = Dbg(port)
    d.cmd("read_ram", addr="0x80069FF0", len=12)

Used for reverse engineering game state (RAM addresses) while the game runs.
"""
from __future__ import annotations

import json
import socket
import struct
import time


class Dbg:
    """The server answers one request per connection, then closes it."""

    def __init__(self, port: int = 4370, host: str = "127.0.0.1", timeout: float = 30.0):
        self.addr = (host, port)
        self.n = 0
        deadline = time.time() + timeout
        while True:
            try:
                self.cmd("frame")
                break
            except OSError:
                if time.time() > deadline:
                    raise
                time.sleep(0.5)

    def cmd(self, _cmd: str, **args) -> dict:
        name = _cmd
        self.n += 1
        req = {"id": self.n, "cmd": name, **args}
        with socket.create_connection(self.addr, timeout=30) as s:
            s.sendall((json.dumps(req) + "\n").encode())
            buf = b""
            while not buf.endswith(b"\n"):
                chunk = s.recv(1 << 20)
                if not chunk:
                    break
                buf += chunk
        for line in buf.splitlines():
            try:
                msg = json.loads(line)
            except ValueError:
                continue
            if msg.get("id") == self.n:
                return msg
        raise ConnectionError(f"no answer to {name}: {buf[:200]!r}")

    def ram(self, addr: int, length: int) -> bytes:
        r = self.cmd("read_ram", addr=f"0x{addr:08X}", len=length)
        if not r.get("ok"):
            raise RuntimeError(r)
        return bytes.fromhex(r["hex"])

    def u32(self, addr: int) -> int:
        return struct.unpack("<I", self.ram(addr, 4))[0]

    def s32(self, addr: int) -> int:
        return struct.unpack("<i", self.ram(addr, 4))[0]

    def press(self, buttons: int, frames: int = 2, **axes) -> dict:
        """Hold `buttons` (bit mask below, 1 = pressed) for `frames` frames.
        The pad word itself is active-low (0xFFFF = nothing pressed)."""
        return self.cmd("press", buttons=(~buttons) & 0xFFFF, frames=frames, **axes)

    def shot(self, path: str) -> dict:
        return self.cmd("screenshot_file", path=path)


# PSX pad bits (1 = pressed; inverted by press())
SELECT, L3, R3, START, UP, RIGHT, DOWN, LEFT = 1, 2, 4, 8, 16, 32, 64, 128
L2, R2, L1, R1, TRIANGLE, CIRCLE, CROSS, SQUARE = 256, 512, 1024, 2048, 4096, 8192, 16384, 32768


def write(d: "Dbg", addr: int, data: bytes) -> None:
    for i, b in enumerate(data):
        r = d.cmd("write_ram", addr=f"0x{addr + i:08X}", val=f"0x{b:02X}")
        if not r.get("ok"):
            raise RuntimeError(r)


JR_RA_NOP = bytes.fromhex("0800e00300000000")


def mod(d: "Dbg", name: str, args: str = "") -> str:
    r = d.cmd("mod_cmd", name=name, args=args)
    if not r.get("ok"):
        raise RuntimeError(r)
    return r.get("reply", r.get("output", str(r)))


def dump_ram(d: "Dbg") -> bytes:
    return b"".join(d.ram(a, 0x40000) for a in range(0x80000000, 0x80200000, 0x40000))
