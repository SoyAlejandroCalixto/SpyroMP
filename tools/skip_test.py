"""For each probed function called during gameplay: skip it and screenshot.

    python tools/skip_test.py [func ...]
"""
import re
import sys
import time

from PIL import Image, ImageChops

from psxdbg import Dbg, mod

OUT = "C:/Users/obscu/code/Spyro-Recomp-Trilogy/.ignore/skip/"
d = Dbg(timeout=60)
print(d.cmd("savestate", op="load", slot=11))
time.sleep(1.0)
mod(d, "mp_probe", "counts")
time.sleep(1.0)
counts = dict(re.findall(r"(\w+):(\d+)", mod(d, "mp_probe", "counts")))
cands = sys.argv[1:] or [f for f, c in counts.items() if int(c) > 0]


def shot(name):
    d.shot(OUT + name + ".png")
    return Image.open(OUT + name + ".png").convert("RGB")


def score(a, b):
    diff = ImageChops.difference(a, b).convert("L")
    c = diff.crop((180, 80, 330, 180))
    return (round(sum(diff.get_flattened_data()) / (diff.width * diff.height), 1),
            round(sum(c.get_flattened_data()) / (c.width * c.height), 1))


d.cmd("savestate", op="load", slot=11)
time.sleep(0.8)
base = shot("base")
for f in cands:
    d.cmd("savestate", op="load", slot=11)
    time.sleep(0.3)
    mod(d, "mp_probe", "skip " + f)
    time.sleep(0.5)
    img = shot(f)
    mod(d, "mp_probe", "skip 0")
    print(f, counts.get(f), score(base, img), flush=True)
d.cmd("savestate", op="load", slot=11)
