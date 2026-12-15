# Spyro 2 NTSC-U (SCUS-94425): RAM and code map

What we know about where the game keeps things, and how each fact was found,
so it does not have to be found again. Addresses are KSEG0 (0x80xxxxxx).
"Seen" means read in a running game; "cheat" means taken from public cheat
codes (almarsguides.com, GameShark / Codebreaker lists) and not all checked.

Tools: `tools/dis.py <exe> <addr> [n]`, `tools/xref.py <exe> <seeds> <lo> <hi>`
(exe = `.build/games/spyro2-ntsc/project/disc/SCUS_944.25`, seeds =
`kits/spyro2-ntsc/seeds/ghidra_funcs.txt`), the debug server (`tools/psxdbg.py`:
`ram`, `write`, `press`, `savestate`, `mod`), and the write tracer:
`d.cmd('wtrace_arm', lo='0x80067190', hi='0x800671A0')` then
`d.cmd('wtrace_dump', addr_lo=..., addr_hi=...)` gives the pc of each write.

## Game flow

| Address | What | Notes |
|---|---|---|
| 0x800681C8 | game state (u32) | 0 = gameplay, 0x0B = title, 1 = talking (Moneybags), 3 = another talk/cutscene. Seen. |
| 0x80066F90 | current level id (u32) | Glimmer = 0x0B (11). Level ids go 10 per world (Summer Forest 10, Glimmer 11, ...). Seen. |
| 0x80067E08 / 0x80067E0C / 0x80067E10 | title phase / substate / frames in substate | See `spyro_title.c`. Seen. |

## Spyro

| Address | What | Notes |
|---|---|---|
| 0x80069FF0 | Spyro state block, 0x40 bytes | x, y, z (s32) at +0, +4, +8; animation from +0x10; +0x14 / +0x1C used by the shadow. Seen. |
| 0x800698D0 | Spyro shadow block, 0x14 bytes | Ground point x, y, z at +4, +8, +0x0C; +0x10 angles; +0x13 = 0 to draw. Seen. |
| 0x80041DBC | DrawSpyro(void) | Reads the state block. Called from 0x8004C5E8 and 0x8004C620 (we patch the latter). |
| 0x800495E8 | DrawSpyroShadow(void) | Called right after 0x8004C620. Reads the shadow block. Found by NOPing calls. |
| 0x8006A248 | health (Sparx) | Cheat. |
| 0x8006712C | lives | Cheat. |

## Level objects (mobys)

| Address | What | Notes |
|---|---|---|
| 0x80066F14 | pointer to the moby array of the current level | Glimmer: 0x801706FC, 218 mobys. Seen. |
| 0x800670BC | pointer to the end of the moby array | Used by 0x8004C3D4. |
| moby + 0x00 | pointer to the moby's AI data | Gone (killed / collected) objects have a non-RAM value here (0x9FA0 seen on a killed enemy). |
| moby + 0x0C | x, y, z (s32) | |
| moby + 0x36 | type (u16) | 1 = gem, 0x78 = Sparx, 200 = decoration (42 in Glimmer), 496 / 554 = Glimmer enemies, 544 = Moneybags. |
| moby + 0x48 | gem: 1 while there, 0xFD once picked up | Seen; the other 90 gems kept 1. |
| moby + 0x53 | gem value (& 0x7F) | Read by 0x8004C3D4. |
| moby size | 0x58 | |

Enemies are idle until Spyro is near. Ripto's Rage enemies drop no gems
(kills count towards power-up gates; "fodder" gives butterflies for Sparx).

## Collected items and progress

| Address | What | Notes |
|---|---|---|
| 0x80067190 | collected bits of the CURRENT level, one per moby index | Set by 0x8004C3D4(moby): bit = index from 0x80066F14, word = 0x80067190 + (bit >> 5) * 4. Only use of 0x80067190 in the code. Where each level's bits are kept between visits: not found yet. |
| 0x80066FB0 | += gem value on pickup | 0x8004C3D4. |
| 0x800670CC | total gems | Cheat ("max gems"); seen moving with pickups. |
| 0x80067660 | gems (another counter, same value) | Seen. |
| 0x8006AC04 + 4 * n | gems of level n | Cheat; Glimmer (n = 1) 0x8006AC08, seen. n: 0 Summer Forest, 1 Glimmer, 2 Idol Springs, 3 Colossus, 4 Hurricos, 5 Aquaria Towers, 6 Sunny Beach, 7 Ocean Speedway, 9 Autumn Plains, 10 Skelos Badlands, 11 Crystal Glacier, 12 Breeze Harbor, 13 Zephyr, 14 Metro Speedway, 15 Scorch, 16 Shady Oasis, 17 Magma Cone, 18 Fracture Hills, 19 Icy Speedway, 21 Winter Tundra, 22 Mystic Marsh, 23 Cloud Temples, 24 Canyon Speedway, 25 Robotica Farms, 26 Metropolis. |
| 0x800670B0 | gems picked up (count) | Seen. |
| 0x80069FD0 + n | orbs of level n (bit flags, byte) | Cheat ("have all orbs" = 0x0F). |
| 0x8006702C | total orbs (byte) | Cheat. |
| 0x8006B264 + n | talisman of level n (byte, 1 = have) | Cheat (Scorch's is listed as 0x80069273, likely a typo for 0x8006B273). |
| 0x80064682 / 0x80064686 / 0x8006468A | swim / climb / headbash learned (u16) | Cheat. |
| 0x8006B084 | levels unlocked | Cheat ("all levels": 0x0101 with a 50000F02 repeat). |

## Code we hook

| Address | What |
|---|---|
| 0x8004C620 | jal DrawSpyro in the object pass; patched to our stub at 0x8000FE00 (spyro_mp.c). |
| 0x8004C3D4 | MarkCollected(moby): sets the collected bit, adds the gem value. |
| 0x80015784 | after the camera matrices are built (widescreen hook). |
| 0x80077E3C / 0x80079878 | title overlay: card line / menu sprite (spyro_title.c). |
