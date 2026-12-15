"""Drive Spyro 2 NTSC from power-on into gameplay (new game), or load save slot 11 if it exists.

    python tools/goto_game.py [--fresh]
"""
import sys
import time

from psxdbg import CROSS, START, Dbg

STATE = 0x800681C8   # game state word, 0 = gameplay
SLOT = 11

d = Dbg(timeout=60)
if "--fresh" not in sys.argv:
    r = d.cmd("savestate", op="load", slot=SLOT)
    if r.get("ok"):
        time.sleep(1.0)
        print("loaded slot", SLOT, "state", d.u32(STATE))
        sys.exit(0)
for i in range(80):
    if d.u32(STATE) == 0 and d.u32(0x80066F90) not in (0, 0x46, 0x47):
        break
    d.press(START if i % 2 == 0 else CROSS, 3)
    time.sleep(1.2)
time.sleep(3)
print("state", d.u32(STATE), d.cmd("savestate", op="save", slot=SLOT))
