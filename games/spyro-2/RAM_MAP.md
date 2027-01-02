# Spyro 2 NTSC-U (SCUS-94425): RAM and code map

> Moved from the earlier PSXRecomp port (git tag `psxrecomp-port`). Methods that name `kits/`, `tools/psxdbg.py` or other PSXRecomp tools refer to that port; the facts about the game hold in OpenPete too unless a line says otherwise.


What we know about where the game keeps things, and how each fact was found,
so it does not have to be found again. Addresses are KSEG0 (0x80xxxxxx).
"Seen" means read in a running game; "cheat" means taken from public cheat
codes (almarsguides.com, GameShark / Codebreaker lists) and not all checked.

Overlay code (0x8007xxxx) is not in the exe: dump RAM with `dump_ram(d)`,
prepend a 0x800-byte header with load address 0x80000000 at +0x18, and run
`tools/dis.py` on that file.

Fastest source in OpenPete: the decompilation in WSL at
`~/openpete/games/spyro-2/spyro-2/` (`asm/` with symbol names, `asm/data/game.data.s`,
`asm/nonmatchings/overlays/level_NN/`) and the recompiled C per overlay in
`~/openpete/games/spyro-2/generated/<overlay>/<overlay>.bin_full.c` (every
instruction with its address as a comment). Grep a field offset in decimal
(`+ 28876)` = 0x70CC) to find every reader and writer of an address, in the exe
(`PSX.EXE_full.c`) and in each level's overlay (`level_11` = Glimmer).

Tools: `tools/dis.py <exe> <addr> [n]`, `tools/xref.py <exe> <seeds> <lo> <hi>`
(exe = `.build/games/spyro2-ntsc/project/disc/SCUS_944.25`, seeds =
`kits/spyro2-ntsc/seeds/ghidra_funcs.txt`), the debug server (`tools/psxdbg.py`:
`ram`, `write`, `press`, `savestate`, `mod`), and the write tracer:
`d.cmd('wtrace_arm', lo='0x80067190', hi='0x800671A0')` then
`d.cmd('wtrace_dump', addr_lo=..., addr_hi=...)` gives the pc of each write.

## Game flow

| Address | What | Notes |
|---|---|---|
| 0x800681C8 | game state (u32) | 0 = gameplay, 0x0B = title, 1 = talking (Moneybags), 3 = fade in after a load, 4 = pause menu, 5 = level load (0x80019230), 7 = flying out of a level (Exit Level), 9 = fade out to the title (0x8001A6F8). Dispatch: 0x8001B140 (`src/update.c`). States 4, 7, 9 seen in a running game with a state log (SPYRO_MP_PAUSE_LOG), December 2026. |
| 0x80066F90 | current level id (u32) | Glimmer = 0x0B (11), Summer Forest 10, Idol Springs 12; a New Game starts in Glimmer. Ids are not 10 per world: the id of level index n is byte 0x80064994 + n (10, 11, 12, 13, 21, 22, 23, 25, 26, 30, ...); id % 10: 0 homeworld, 1-4 a level with a talisman, 5 speedway, 6 boss. From game.data.s; Glimmer and Summer Forest seen. |
| 0x80066F54 | current level index n (0..28) | The index of every per-level table (gems, orbs, talismans, visited, gem bits). Seen 1 in Glimmer, 2 in Idol Springs. |
| 0x80067E08 / 0x80067E0C / 0x80067E10 | title phase / substate / frames in substate | See `spyro_title.c`. Seen. |
| 0x800683A0 / A4 / A8 | `g_Pad.state`: held / pressed / released buttons, pad.h bit layout (L2=0x1 .. square=0x80, select=0x100, start=0x800, up=0x1000, right=0x2000, down=0x4000, left=0x8000). Written by the pad read `func_8001271C` (first call of update 0x8001B140): pressed = `D_8006A9DC` & ~previous held. The title overlay acts on pressed (reads 0x800683A4 27 times). From the decomp `include/pad.h` and `asm/nonmatchings/pad`; values seen in OpenPete (Enter = start 0x800). |
| 0x8006A9DC | current buttons in the pad.h layout, decoded from libpad's `g_PsyqPad` (0x8006A95C, 8 raw bytes, active low) by `func_800121B0`. In OpenPete, writing it or `g_PsyqPad` before the pad read changes nothing (the engine refreshes them inside the read), and writing `g_Pad.state` after the read does not move the card-read step either. What works: the engine's pad filter (mod API 15 `pad_filter`, PsyCross override channel). Seen in OpenPete. |
| title (phase, substate) | (0,0) intro, (0,1) logo, (0,2) the Press Start screen: left by cross (and by the player's Start) into (0,3); left alone ~19 s it also goes to (0,3) by itself and on to the attract demo. After Start: (0,3) ~0.9 s, (0,0), (1,0) 41 frames (the box slides down), (2,0) ~1.3 s, (2,4) ~0.3 s, (0,1), then (1,1) the New Game / Load Game row; (1,3) is "Select File for New Game". The frames counter at +8 counts ~30 per second. Seen in OpenPete with a phase log (SPYRO_MP_DEBUG); the slide timing is judged from the player's view, not measured. Each card step takes about 2.5 to 4 s in OpenPete. `func_80012488` (the attract demo's input) only runs when `[0x80067024]` (demo mode) is set; [0x80066F04] is its buffer pointer, 0 otherwise. Seen in OpenPete with a debug log. |
| title card cache | 0x80067E70 points to the card buffer. The three save records start at +0x200, +0x800 and +0xE00; byte +0x11 of each record is nonzero for an occupied save. 0x80067E14 is the cursor, and 0x80067E20 / 0x80067E24 record that a save was loaded and which zero-based file was selected. Phase 1 substate 2 is the Load Game file picker, confirmed by the title assembly at 0x8007BB68 and the title log in a two-instance join. Other details are from the title assembly at 0x8007B8B4–0x8007B934 and 0x8007BEE4. |
| 0x80011ADC | main loop | Calls `__main` (0x80054834) and init (0x80011E9C), then loops forever: update 0x8001B140, then draw 0x800156FC. One iteration per game tick in every state (title, loading, gameplay). From the spyro-2 decompilation (`src/main.c`, used by OpenPete). An override of 0x8001B140 works as a per-tick hook in OpenPete. |

## Spyro

| Address | What | Notes |
|---|---|---|
| 0x80069FF0 | Spyro state block, 0x40 bytes | x, y, z (s32) at +0, +4, +8; animation from +0x10; +0x14 / +0x1C used by the shadow. Seen. |
| Spyro +0x2C | Reflection depth. The native object pass draws the reflection at Z minus twice this depth, then clears the field for the upright body and restores it afterward. The multiplayer body pass must also clear the field for remote Spyros. | NTSC-U `0x8004C590`–`0x8004C650`. Colossus captures on the ice contained depths 360 and 362 while both players stood still. |
| 0x800698D0 | Spyro shadow block, 0x14 bytes | Ground point x, y, z at +4, +8, +0x0C; +0x10 angles; +0x13 = 0 to draw. Seen. |
| 0x80041DBC | DrawSpyro(void) | Reads the state block. Called from 0x8004C5E8 and 0x8004C620 (we patch the latter). In OpenPete an `override_addr` on it, calling the original again with the block shifted, draws a second Spyro in both the native Vulkan and the PsyCross render; the shadow (0x800495E8, ground x at shadow state +4) and DrawFlame work the same way through `api->call`. Seen. |
| Spyro body colours | Every face is textured with a 4-bit palette. The 20 palettes sit in VRAM at x = 960, 976, 992, 1008 and y = 257 to 261. The vertex colours are mostly greys: 55 of the 82 used, and 86% of the references. The other 27 carry a slight tint, some of it purple (0xAD7CAD, 0xB57EB5), so a recolour must handle both. Face stream at 0x801DE9B8 and colour block at 0x801E00C8 in the dumps read; reach both through the Animation table (0x80066F24, entry +8 and +0x0C). | Read from 11 saved RAM dumps, all identical. Palettes read in Glimmer with OPENPETE_VRAM_PEEK: the purple body has hues from 195 to 330 degrees at 15 to 50% saturation, and everything else (belly, horns, wings, mouth) sits between 0 and 60, so hue alone separates them. This VRAM area is empty in the title screen dump. The native renderer draws other colours from recoloured copies of these palettes (`openpete_native_player_clut`), never by changing VRAM. |
| 0x800495E8 | DrawSpyroShadow(void) | Called right after 0x8004C620. Reads the shadow block. Found by NOPing calls. |
| 0x8006A248 | health (Sparx) | Cheat; seen: 3 at full, writing 1 turns Sparx green at once. |
| 0x80067028 | pointer to Sparx's moby (type 0x78) | Seen 0x80174C14 in Glimmer = index 201 of the fixed array. Written only at level setup (0x8001C734). |
| 0x80061ADC + 4 * health | Sparx colour table | Sparx's AI writes moby +0x54 = this every frame (0x80073830), so the moby carries its colour. |
| 0x80072F00..0x80073900 | Sparx's AI (overlay code in RAM, Glimmer) | s4 = Sparx moby; writes +0x4C, +0x54, position. Disassemble from a RAM dump (see Tools). |
| 0x8006712C | lives | Cheat. |
| Spyro +0x50, +0x54, +0x58, +0x5C | Action, action substate, broad movement mode, ticks in action (u32). | Decomp `func_800351D8` sets the action, its mode and its initial substate; `func_800350D0` advances the counter. Actions 0x0C and 0x15 are grounded and airborne charge (square enters 0x0C, seen in Glimmer). Action 0x2E is headbash, gated by 0x8006468A in `func_80035D38`, and substate 1 calls the landing hit query (`func_80032AB4`). |
| Action 0x0D | Charge collision recoil. `func_80035D38` enters it at 0x8003708C when the collision normal opposes motion or speed collapses. `func_800351D8(0x0D)` sets movement group 1 and substate 0, reverses and quarters the horizontal velocity, clamps negative vertical velocity, plays the impact sound and requests controller vibration. The initializer does not use the damage path. From the decompiled assembly; multiplayer flame hit observed in Colossus with action 0x0D, position displacement, full Sparx and unchanged lives. |
| 0x80067E84 | `g_Camera`, 0x1F4 bytes. `+0x46` and `+0x48` are 12-bit pitch and yaw (u16). `+0x28` is the camera position, and `+0x4C` the camera mode, where 7 is first-person aiming. Spyro's angles `+0x64`, `+0x68` and `+0x6C` are also 12-bit. `func_8002A164` turns them into bytes `+0xC`, `+0xD` and `+0xE` after movement. | Decomp `asm/data/game.bss.s` and the superflame spawn at `level_23` `0x80080F00` (`RotVec8ToMatrix` from `+0x46 >> 4` and `+0x48 >> 4`). The free-flight cheat (`/ff`) steers by camera yaw. Pending in-game check of the d-pad directions. |
| Spyro +0x7C..+0x87 | Accumulated movement vector for the current tick (s32 per axis, 1/64 position units). | Decomp and asm: `func_8002A07C` clears it, `func_80033300` adds movement (+0x94), and `func_800347A4` dispatches collision and movement before state changes. `func_8002D9C4` also adds movement of the current platform, in units shifted left six bits. Adding an impulse before the dispatch moved the receiving Spyro in a running two-instance Glimmer test. |
| Spyro +0x90 | Vertical velocity (s32). Falls by 384 a tick. +3400 in the bonk state (0x0D) raises Spyro about 440 units, then state 0x06 takes over the fall. | Verified at runtime with `SPYRO_MP_HIT_LOG=1`, which logs each tick of a player hit. |
| Spyro +0x58 = 0x0B or 0x0C; +0x50 = 0x2A for swim charge | Water locomotion, including surface swimming. +0xFC holds the water plane height used for the transition checks. | Aquaria Towers overlay asm: `func_level_22_8006F0D0` maps actions 0x28 and 0x29 to group 0x0B and 0x2A to group 0x0C and enables the charge collision flag. The transition at 0x8006FF0C in `func_level_22_8006F9A0` enters 0x2A from a square hold. `func_level_22_8006EC1C` delegates to the same collision functions as land. Reading of the overlay, pending in-game verification. |
| Water detection (`0x8002D054`–`0x8002D0D4`) | The player probe copies position, adds `0x264` to Z, and calls `0x8003EE84` downward with range `0x4C8` and return address `0x8002D07C`. A nonzero probe result with nonzero `0x8006ABA4` stores the signed plane at Spyro `+0xFC` and sets byte `+0x108`. A failed probe clears `+0x108` and clears the plane if the previous probe also failed. | `asm/nonmatchings/spyroupdate/func_8002CC88.s` and the generated return address. In the first Aquaria pool both instances had the same surface geometry, but at X 62,956, Y 56,218 the guest stood at Z 12,651 with plane 0. The host swam at the same X/Y with detected plane 15,360. |

### Spyro's actions, for characters and movesets (2026-12-28)

Used by `mods/spyro-mp/native/spyro_mp_character.c`. "Seen" means that a trace of a run in Glimmer showed it
(`SPYRO_MP_CHAR_LOG=1`). The rest is read from the decompiled `func_800351D8` and not seen yet.

| Action (+0x50) | Mode (+0x58) | What it is |
|---|---|---|
| 0, 14 | 0 | Standing. 0 seen. |
| 7 | 0 | Breathing fire while standing. Seen. |
| 1, 2, 22 | 1 | Walking and running, by the speed at +0xB8 (up to about 0x11B8 on flat ground). Seen. |
| 3, 4 | 1 | Skid and turn. 3 seen. |
| 5 | 2 | Jump. +0x54: 0 rising, 2 button released, 1 or 4 falling. 0, 1 and 2 seen. Mode 0x0D is a jump while climbing. |
| 0x2F | 0x0D | Ladder grab. US executable at 0x80036724 checks jump substate 1 before calling 0x8002D328(4) (learned ability at 0x80064686, contact at +0x106, type 8 probes). Success at 0x80037434 calls 0x800351D8(0x2F). Glimmer pad trace confirmed 0x2F then 0x32 when the same probe succeeds in jump substate 2. |
| 6 | 3 | Fall. Seen. |
| 12 | 4 | Charge. Seen. |
| 13 | 1 | Bounce off a wall. Seen. |
| 15 | 7 | Hurt. |
| 16, 24 | 5 | Glide. 16 seen. |
| 17 | 2 | Hover at the end of a glide. |
| 0x13, 0x26 | 0 | Standing in a conversation, and leaving it. Seen with the mole. |
| 21 | 4 | Jump out of a charge. Mode 9 is the supercharge. |
| 46 | 0x0F | Headbash. +0x54 = 1 on the landing hit. |
| 0x1A, 0x3C, 0x3D | | Squashed, towed, supercharge. |

- Velocity: +0x94, +0x98, +0x9C is the one to change. A jump writes 0xDC0 to +0x9C on its first tick (+0x5C = 0),
  while +0x88..+0x90 still holds the old one. The game copies it to +0x88 a tick later, before it takes off 192 of
  gravity. +0x7C..+0x84 is the resulting step of the tick. Seen.
- Spyro's position is 0x164 above the ground: z 9831 with the shadow at 9472. Seen.
- Moveset hits go through 0x8004055C and 0x8003DC64 with the native bits: flame 0x10000, headbash 0x80000,
  charge 0x200000, supercharge 0x600000. Read from the native calls. The flame one killed the thief of Glimmer
  (fixed moby 0, type 496) from a moveset, and a partner saw it die. Its body keeps Spyro 795 units away: a sphere of
  radius 330 did not reach it and one of 500 did. Fixed moby 1, same type, took neither that nor the native flame.
- 0x8004055C first compares boxes, with the byte at the start of the actor's collision data times 32 added to the
  radius, so it reaches well beyond the model. It returns one of the actors hit, which can be Sparx (0x78). Seen: a
  sphere 80 units under the feet broke a basket (0xC8) with the feet 666 above its origin.
- The charge compares each step with its velocity (+0x94, 7808 at full speed). A step of about half or less counts as a
  wall and starts action 13. Seen: a slide that slowed down bounced on tick 11 in five open places, and with steps
  of at least 0.56 it no longer did.
  The check is `B8 >= 0xC81 && 2 * BC < B8`: +0xB8 is the speed asked for, +0xBC the real one. Read in case 12 of the
  state update.
- Damage bits at moby +0x18 can stay for ever on a live object that never reads them. Seen in Glimmer on mobys 15
  (type 0x1CC) and 184 (0x8C) in state 0. Only a bit that was not there before the call means a hit.
- Stick: 0x8002B36C writes +0xAC (heading, stick plus camera yaw) and +0xB4 (speed) while Spyro walks. In the air they
  hold something else, and in a skid +0xB4 is 0 with the stick pushed. The sample is at the pointer in 0x80066F38
  (+0 held, +0xE x, +0xF y, centre 0x7F) and 0x8006839E tells an analog pad. Seen.
- g_Pad after its read: totals at 0x800683A0, then one sample of 16 bytes per vblank from 0x800683B0 (held, pressed,
  released, sticks), with the count at 0x80067018. Actions start from `pressed`; the height of a jump reads `held`.
  Editing totals and samples right after 0x8001271C hides a button in the same tick. Seen.
- Jump with cross held for 20 ticks: 1305 units. With a short press: 661 to 719. The charge moves about 3900 units a
  second. Running moves 4253, measured by position in Glimmer; the 2560 written here before was wrong. A jump
  with cross held lasts 1.07 s. Seen.
- Crash 2 (USA), from `WillC` in S000000A.NSF and SCUS_941.54, in its units / 256 per second: gravity 16000, normal
  jump 4188 at take-off, high jump 5681. Cross held takes 4848 off the gravity going up, 2424 coming down and
  2868 in the high jump. Slide: 9 ticks of 1/30 s at 12/7 of the running speed. It always ends in the crouch (state
  16, velocity 0) and getting up (state 17) goes back from frame 5, one a tick, to walking (state 4) at frame 2: 4 ticks
  still. States 1 and 4 start a slide on a new press of square with a direction; the spin (22) and 17 do not. Spin: 12 ticks. Speeds are
  rows of 5 words at 0x8005B7B0, gravity at 0x8001E2B4 of its executable. Read, not run.

### Format of an animated model (drawn by 0x80044504)

Read from the assembly and confirmed by drawing a new mesh with it on 2026-12-28.

- Models are found at 0x80068C94 + 4 * type, 0x300 entries. No model and no object in any of the 28 levels
  listed with `SPYRO_MP_CHAR_TYPES=1`: 0x2F5 to 0x2FF, 0x2AC to 0x2B7 and
  0x2D2 to 0x2D7. The characters use these (`kTypes`).
- PlaySound is 0x80050720 (a0 sound id, a1 object or 0, a2 flags; returns the voice, or -1 for none). Callers read the id
  from the byte table at `[0x80067020]`. `[0x80067068]` holds 20 bytes per sound: +0x06 volume (of 0x3FFF), +0x0C and +0x0E pitch
  range, +0x10 only once, +0x11 priority. `[0x80066D48]` is the sound option, 0 to 10. 0x80050A40 stops a voice and 0x80050B74
  tells if it still belongs to an object. Spyro's own calls come from 0x8002FF80 (mouth and flame) to 0x800369D0
  (movement). Seen: table entry 0x02 starts a charge, 0x21 is its steps, 0x12 the bump, 0x10 an entry into walking and 0x06 the
  charge under water. Returning -1 without playing is safe (seen on land, in water and in a speedway).
- The mouth `[0x8006A15C]`: 0 rest, 1 breathes fire, 2 grabs, 3 holds, 4 spits, 6 shoots the superflame, 7 bubbles under
  water. 0x8002FC20 updates it and 0x8002F08C the flame after it. Both add smoke and sparks as loose particles through
  the level's function at `[0x800670FC]`, so hiding the flame leaves them. With that word at 0 they add none (**Seen**,
  Ocean Speedway). The sound of the flame starts with the mouth already at 1.
- Ice is mode 0x10 with action 9, moving or still (**Seen** on the rink of Colossus). It allows the flame, and square
  does nothing. The puck is caught on contact and shot with circle from mouth state 3, like any carried object.
- While g_Spyro +0x1C4 (superflight) is not 0, cross in the air starts action 0x21, and any glide (0x10) becomes it
  too. While +0x1CC (supercharge) is not 0, square starts action 0x3D in mode 9, even standing. **Seen** with both
  words written by hand: Glimmer for the flight, Idol Springs and Hurricos for the charge. In Glimmer, which lacks that
  power, writing +0x1CC froze the game at the first charge.
- Left alone, Spyro fidgets in action 0x13 or 0x26 every few seconds. In a conversation
  `[0x800681C8]` is 1, whatever the action (**Seen** in Glimmer).
- Writing back the 0x1F4 bytes of `g_Camera` after every update holds the camera still. Turning Spyro (+0x6C) without that
  makes it circle around him for ever (both seen in Summer Forest).
- Model +0x3C + 4 * clip points to the animation header: +0 frames, +1 colours, +3 depth shift, +4 / +5 vertices of
  the near and far mesh, +7 radius / 64, +0x0C base vertices, +0x10 / +0x18 faces, +0x14 / +0x1C colours,
  +0x20 frame data, +0x24 one entry of 8 bytes per frame.
- A frame entry holds the halfword offset of its vertices. Bit 25 says that the first vertex is a pair of halfwords
  and bit 31 that there are no face patches.
- Vertex as a pair of halfwords: `3 | (down & 0xFFC) | ((right >> 1) & 15) << 12`, then
  `(forward & 0x7FF) << 5 | ((right >> 5) & 0x3F)`. The two fields of the second one share bit 5: the lowest bit of
  `forward` is the sign of `right`. Without that, a vertex jumps 1024 units to the side. Seen.
- Face: a word with four vertex indices, a word with the texture flag, three colours of 7 bits and the two-sided
  flag, and three words of texture coordinates when it has a texture. Triangles repeat the last index and go
  clockwise on the screen.
- Moby +0x40 is not a fraction. It indexes the table at 0x80062868: high nibble the length of the step (0 = 16),
  low nibble the place in it. The value found is what blends the two frames. Read in a run.
- The engine draws Spyro's shadow and flame only after his model in the same tick. Use
  `player_draw_hidden` to replace the model and keep both.

## Level objects (mobys)

| Address | What | Notes |
|---|---|---|
| 0x80066F14 | pointer to the moby array of the current level | Glimmer: 0x801706FC; 201 fixed mobys, then Sparx (index 201) and others spawned at level setup (218 counted up to the first all-zero moby). Seen. |
| 0x800670BC | pointer to the end of the fixed moby array | Despawn: below it = 0xFD, else 0xFE and 0x80066F3C -= 1. (end - array) / 0x58 = 201 in Glimmer on two instances (seen, December 2026): the same on every player, unlike a count that runs into spawned mobys. |
| Sunny Beach (level 23) | 202 fixed mobys, 8 spawned at setup. The swim-ring enemy: type 176 (index 11 seen), its ring a separate moby of type 184 spawned at setup with +0x3A = the enemy's index (index 204 seen); five type-184 rings in the level. | Seen in the user's game with scripts/dev/read-ram.py, December 2026. |
| Sunny Beach boxes | Group 1 at `[0x800670E0]+4` points to u16 indices 9, 12, 13, 14, 34, 37, 38 (last has bit 15). Type BA consumes damage bit 0x100000 and breaks in state 1. Advisor Gromit 41 (B6, AI +2C links 15) calls 0x80039218(1), stores remaining at 0x80066FEC and, if zero with bit 1 clear at 0x80067148, sets AI +5 to 2 and zaps before the talk check. | NTSC-U level_23 0x8007CB2C, 0x8007C410–C5B4. Both December 20 dumps had 14 and 38 gone and five remaining. The mod gates this query and preserves pending local box damage across replicated shot calls at 0x8007DF10, E064 and E108. Multiplayer verification pending. |
| Sunny Beach chef | 31 (BB) links pot 39 via AI +30. AI +94 phases 1/5 await entry, 2/6 run, 3/7 trigger rewards (bits 2/4). AI +40/+41 are cumulative limits 3/13, +42 cursor, +43 active, +48/+4A timers. Entry checks at 0x8007CF7C/CF94. Failure decrements phase, saves it and starts the camera at 0x8007D014–D0E4. The second retry restores cursor from +40 at 0x8007D6D0. | NTSC-U level_23 0x8007CD10–D6F0. December 20 live dumps of both clients showed phase 5, prompt 4, cursor and active zero, no dynamic turtles, permanent bit 2 on both but 0x80067148 differed (0 vs 2). Prompt 4 asks the player to approach the pot, 3 is the final taunt. Retry fix pending gameplay verification. |
| Sunny Beach overhead camera | Pot 39 (125) checks 0x80066F30 and calls 0x8001F1E4(pot, 0x13) or clears mode 0x13. Mode and target are 0x80067FEC and 0x80067FF0. Chef AI +0x4C and +0x64 are entry strips. Both exclude the center of play. Helpers now use a pot-relative radius of 12288 (13312 to leave), Z at least pot Z minus 1024. These are mod thresholds. | NTSC-U level_23 0x8007CF74–CFB0, 0x8007DD24–DD64 and 0x8003873C. December 20 suspended snapshots at (92664,35822) and (92332,34451) fail both native strip tests. Offline checks passed with those coordinates and all three spawn lanes. Suspended snapshots cannot establish live packet timing. Two-player visual check pending. |
| Sunny Beach baby turtles | Dynamic B3 spawned at 0x8007D2B8 has AI +0 pointing to chef, halfword +E zero. Fixed B3 instead has +E = 1 and +2C linking a box. Hit handlers at 0x8007AA08–AC1C use local Spyro to derive AI +6/+8/+A and enter 2 or 4. State 12 can set chef +49 at 0x8007B3DC. Chef ignores states 3/13 in its completion scan. | NTSC-U level_23 disassembly and fixed mobys in December dumps. Dynamic replication and hit direction pending two-player verification. |
| Sunny Beach pressure plate, type `0xBC` | Fixed mobys 4, 20, 33 and 68. AI word `+0` is the terrain animation it drives (20: animation 3, the door). AI `+0x10` counts linked turtles at AI `+4...`. AI `+0x14` is a release delay counted down by the frame delta. Byte `+0x18 = 2` latches it down after a turtle press. The plate is pressed when `g_Spyro+0x144` (`0x8006A134`, the moby Spyro stands on) is the plate and `g_Spyro+0x58 != 4`, or when a linked turtle lies within 500 units. State 0 runs the door backward with `TerrainAnimFrame`. A press plays its sound, sets `+0x48 = 1` and the pose (`+0x40 = 0x72`, `+0x3D = 1`). State 1 restarts the door with `TerrainAnimFlags(id, 0xFC, 0)` and returns to state 0 once no press is left, `+0x18 != 2` and `+0x14 == 0`. | NTSC-U `level_23` type dispatch `0x80071610`, handler `0x8007D6F8`–`0x8007DA14`, delay `0x80037EF0` mode 4. Live RAM on both clients in December 2026 had host plate 20 in state 1 with `0x8006A134` equal to the plate, and guest plate 20 in state 0. Plates 4, 33 and 68 link to type B5 actors 5, 8 and 69 and drive animations 0, 1 and 2. At 0x8007D98C–D9A0 a non-player hold records the latch for checkpoints. December 20 dumps with orb flags 7 on both clients had only plate 4 latched. Earlier dumps had all three latched. All plates now run locally. X bit 0 is plate 20, bits 1–3 are plates 4/33/68. U merges only the latter three latches during a visit. Paired native reward tests passed on December 20. |
| Sunny Beach open door frames | Plate AI +0x20 selects direction. Animations 0/1/2 stop with flags 2 on frames 10/0/10. Check all 21 entries in terrain lists 2, 4 and 6. A distant plate can stay in state 0 despite latch 2. A checkpoint reload can restore state 1 but leave animation 1 at closed frame 10. Reapply after terrain setup. | NTSC-U 0x8007D920–D95C and paired sandbox traces. Simulated final breaks and chef phases 3/7 triggered native StartDialog for 41/31/31. Both clients reached orb masks 1/3/7. All tracks returned to open after forced spectator resets and a death reload on the recipient. No manual traversal test. |
| Sunny Beach physical doors | List 6 entry +4/+6 holds u16 triangle count/start. Live triangles are 12 bytes each at [[0x800673FC]+0x14]. NTSC-U 0x80022B90-0x80022C94 skips stopped entries before updating triangles. Setting a stopped frame alone left doors closed. Resume each stopped closed track independently. | December 20 paired dumps with mask 7. At (35322,61902) door 1 (68 triangles at 0x800DD7EC) matched closed geometry despite frame 0. At (48685,74255) door 2 (180 at 0x800DDB1C) matched closed despite frame 10. Paired sandbox playback matched open triangle checksums after simulated rewards, spectator resets and checkpoint reload. Manual crossing pending. |
| Damage functions `0x8004055C` and `0x8003DC64` | Sphere against actors. `a0` position, `a1` radius, `sp+0x10` damage bits, `sp+0x14` the actor that does the damage, which is skipped. Each actor hit gets the bits OR'ed into `+0x18` (`0x80040BC8`), and one of them is returned. The caller writes the direction of the hit to its `+0x51`. A superflame shot passes `0x00970000`. Its trail children, state 2, do no damage. | Disassembly of the resident code, and paired runs that read the shot at `sp+0x14` in every level swept on 2026-12-26 (**Seen**). |
| Superflame shot, type `0x1E3` | With the superflame timer `g_Spyro+0x1D8` or the permanent flag `0x800698BB` set, the flame button sets head state `g_Spyro+0x16C = 6`. At `0x80030700` this calls the level's spawn function `[0x800670B4](type, 0)`. The type is `0x1E3`, `0x1F8` underwater, or `0x270`/`0x2C2` for other head-state words. The `0x1E3` spawn with no parent places the shot 500 units ahead of the local Spyro, or ahead of the camera in camera mode 7. AI holds an s16 velocity at `+0`, `+2` and `+4` with magnitude `0x1B8`, lifetime byte `+7 = 0x6E`, a trail pointer at `+8` into the type `0x407` actor, and the sound handle at `+0xC`. Angles go to moby `+0x45` and `+0x46`. On the first update (`+0x49 == 0`) the shot initializes the trail at that pointer: halfwords 1 and 1, then its position. It then tests the line from itself to the local Spyro (`0x8003CE38`) and explodes if the line is blocked. Spawned trail children share type `0x1E3` but have a parent and zero velocity. | NTSC-U `func_8002FC20` and the `level_23` spawn at `0x80080EAC`–`0x8008111C`. The flight handler is at `0x8007DE40`. Live Sunny Beach RAM showed despawned type 483 dynamic mobys. The mod replicates `0x1E3` shots with message `F`, pending in-game verification. |
| Powerup gates, types `0x1CC` to `0x1D3` | AI `+0x60` is the power, `+0x64` the spirits needed, `+0x58` the time. The type does not tell the power. Power 0 sets `g_Spyro+0x1D4`, 1 supercharge (`+0x1CC`, `+0x1D0`), 2 flight (`+0x1C4`), 3 superflame (`+0x1D8`), 5 `+0x1E0`, 7 `+0x1DC`. | Read from the gates in one RAM dump per level (2026-12-26). Superflame: Aquaria Towers, Sunny Beach, Zephyr and Scorch only. Supercharge: Idol Springs, Hurricos, Fracture Hills, Robotica Farms. Flight: Glimmer, Crystal Glacier, Magma Cone, Metropolis. Metropolis also copies the flight time to the superflame timer at `0x8007CAD4`. Ripto's Arena writes that timer at `0x8007F1D0` and `0x8007F8E8`. Elsewhere it needs the permanent flag. |
| setup-spawned mobys | between the fixed array's end and the end marker (+0x48 = 0xFF), spawned while the level loads: the same list, at the same indices, on two instances (Glimmer: 17, types 120 Sparx, 260, 556; Sunny Beach: 8, types 120, 184, 260). | Seen with two instances (world log "scan" line). |
| spawned mobys | after the fixed array; the level overlay's spawn function (Glimmer 0x8007E1F8 (type, parent moby), via 0x80041290) clears the moby, sets +0x36 = type and +0x3A = the parent's index (0xFF = none) | Gems out of baskets and vases are spawned this way, so their index differs between instances and Despawn leaves 0xFE (not 0xFD) in their +0x48. From the decomp (`moby_spawn/func_level_11_8007E1F8.s`). |
| 0x80067008 | level tick: ticks since the level began running | Level overlays build load-time state while it is < 10 (Glimmer's Moneybags). From skip_to_level.c and the Glimmer overlay. |
| 0x80067174 | pointer to the bucket list heads (one word per bucket) | |
| 0x80066F3C | count of dynamic mobys | +1 on each enemy kill (it spawns something, likely the fodder/butterfly). |
| moby + 0x00 | pointer to the moby's AI data | Seen 0x00009FA0 here on enemy 0 (type 496) right after flaming it, with +0x34/+0x35 = 0 and +0x44..+0x4B changed, but about a second later the moby was back to its exact alive bytes at the same spot. Not a reliable "dead" marker; may even be a save-state-load artifact (every try began with a state load). The real death marker is +0x48 = 0xFD (below); +0 keeps its pointer on a real kill. Writing that 0x9FA0 state into a live moby (and keeping it) stops the game from picking up gems. |
| moby + 0x04 | next moby in its bucket list | Used by Despawn. |
| AI blocks | each moby's +0 points at its AI data; the fixed array's blocks sit one after another, so a block ends where the next one starts. After the last one come the blocks of mobys spawned later (seen: moby 218, first after Glimmer's fixed array, AI at 0x80176CF4), which differ between instances. Overwriting one crashed the game (AdEL at 0x80074D50: the AI's first word, a pointer, became 0x0A). Seen in a crash report (psx_last_run_report.json). |
| moby + 0x0C | x, y, z (s32) | |
| moby + 0x34 | bucket index (s16), < 0 = in no bucket | Despawn unlinks from [0x80067174] + 4 * index. Free gems have -1 (seen). Never write +0x04 / +0x34 from another instance: a moby missing from the bucket its +0x34 names hangs the game forever (see 0x80041538). |
| moby + 0x3A | index of the moby a gem came out of (0xFF = none) | AddGem marks that one collected instead (disassembly). |
| moby + 0x49 | gem colour: value = byte [0x80064428 + colour] = 1, 2, 5, 10, 25 | Disassembly; colour 1 = 2 gems seen. |
| moby + 0x36 | type (u16) | 1 = gem, 0x78 = Sparx, 200 = decoration (42 in Glimmer), 496 / 554 = Glimmer enemies, 544 = Moneybags. |
| moby + 0x48 | state byte: 0xFD = despawned (fixed array), 0xFE = despawned (dynamic), 0xFF = end of the array | Gems go 1 -> 0xFD when picked up; enemies 0xFD when killed (seen on 3 kills of type 496, +0 kept its AI pointer). Written by Despawn. |
| moby + 0x52 | zone byte | The moby pass skips a moby whose zone is not flagged visible (table at gp + zone). |
| moby + 0x53 | gem value (& 0x7F) | Read by 0x8004C3D4. |
| moby + 0x54 | colour (Sparx) | See the Sparx colour table. |
| moby size | 0x58 | |

Testing gem pickups by script: write Spyro's x, y, z (0x80069FF0) onto the
gem with z + 100, about 15 times 0.1 s apart (one write is not enough); +0x48
goes to 0xFD and 0x800670CC goes up. Killing enemy 0 by script: load slot 11, put
Spyro 400 units in +x of the enemy (angle 0), press circle 5 times 0.4 s
apart; +0x48 goes to 0xFD within ~4 s (worked on enemies 0, 1, 2 at angle 0;
other angles mostly miss).

Enemies are idle until Spyro is near. Ripto's Rage enemies drop no gems
(kills count towards power-up gates; "fodder" gives butterflies for Sparx).

### Glimmer mole and lizards (level 11)

Source: recompiled `generated/level_11` and the archived mole patch. Status:
pending runtime verification with the new design (local challenge per client,
progress by snapshot).

| Address | What | Notes |
|---|---|---|
| mole = moby 37 | class 0x242, AI pointer at +0 | Mole states 2 and 21 are copied like enemies (closest player owns it, 10 Hz, never AI +0x34 / +0x56); 0, 7, 10 and 11 stay local per client. Walk copy verified headless (2026-12-18), pending the owner's in-game check. Snapshot sync verified headless in both directions (two clients, 2026-12-18); moby +0x34 word holds bucket (low) and type (high): never zero it whole. The mole's AI block is at least 0x58 bytes (native accesses up to +0x56), but `s_ai_len[37]` from scan() can be 0 when it is the last block: the mod uses a fixed 0x58. Status: pending verification. +0x48 state (0 idle/dialogue, 2 walking, 7 tossing a rock, 10 reward, 21 stop waiting for the player), +0x3D animation, +0x46 yaw. |
| mole AI +0x30 | route pointer, constant | current waypoint s16 at route +0x02. |
| mole AI +0x34 | pointer to its spawned rock | At an idle stop (state 0) it holds the rock offered on the ground; after the throw it is a stale pointer to a recycled slot. 0 is the native "no rock" value (0x80078E54, 0x80079078). Provenance: live RAM of two clients, 2026-12-18. Local to each client: streaming it made the receiver's mole point at a foreign object (bug 2). |
| mole AI +0x38..+0x4C | six lizard moby indices (u32) | |
| mole AI +0x50 | step (u8) | Step++ at 0x80078980. |
| mole AI +0x56 | relocation timer (u16) | Hits write 60 at 0x800789E8 and 0x80078A5C; 0x80078804 consumes it and teleports via 0x8001F524. Streaming it teleported every player (bug 1). |
| lizard | class 0x22F, fixed array | The hit path sets +0x49 = 1 on the next lizard and 0x80066F30 = 1 (challenge context). HUD counter 0x80066FEC. |
| rock | class 0x23D, spawned, +0x3A = 37 | Class 0x23E (lizard marker) is also part of the challenge. |
| 0x244, mobys 51 to 53 | update 0x8007604C, no local pointers | Not a trigger: damage 0x10000 breaks it (state 1, then 2) and a charge (0x20000) shakes it. Streamed like any object since 2026-12-26 (**Seen**, both roles). |
| 0x8006A15C | rock held by the local Spyro (!= 0) | Seen 3 while the rock was in the host's mouth. Rejecting snapshots while it was set kept a co-op host's mole at the old stop for a whole walk (owner's 4/6 report, 2026-12-18, host log `rejected (held)`). The mod now applies the progress and only keeps the local rock (no despawn, AI +0x34 restored). Headless test: join applied step 2 with this word at 3, lizards 0 and 1 at 0xFD, the word unchanged. Owner check pending. |

## Collected items and progress

| Address | What | Notes |
|---|---|---|
| 0x80067190 | collected bits of the CURRENT level, one per moby index | Set by 0x8004C3D4(moby): bit = index from 0x80066F14, word = 0x80067190 + (bit >> 5) * 4. Only use of 0x80067190 in the code. Where each level's bits are kept between visits: not found yet. |
| 0x80066FB0 | += (moby +0x53 & 0x7F) per collected moby | MarkCollected 0x8004C3D4. +1 per enemy kill (+0x53 = 1 on type 496). Kill counter for the level, shown by the HUD. |
| 0x80066EFC | Native local spirit count. Powerup gates compare this against their configured threshold. | Colossus gate type `0x1CD` reads it at `0x80076904` and `0x80076C28`. Gate AI word `+0x64` was 11 for both gates in live dumps. Both players had 12 in the shared counter and HUD, but this counter was 8 and 7. Other level overlays use the same address. Cloud Temples demo setup at `0x80074660` sets it to 30. |
| 0x8006765C | HUD counters (animated toward the real values) | +4 shows 0x800670CC (gems), +0xC shows 0x80066FB0, then lives 0x8006712C. Updated by 0x8005199C from 0x80051DC4. Do not sync these; sync the real values. |
| 0x800670CC | total gems | Cheat ("max gems"); seen moving with pickups. |
| 0x80067660 | HUD copy of the gem count (0x8006765C + 4) | Seen. |
| 0x8006AC04 + 4 * n | gems of level n | Cheat; Glimmer (n = 1) 0x8006AC08, seen. n: 0 Summer Forest, 1 Glimmer, 2 Idol Springs, 3 Colossus, 4 Hurricos, 5 Aquaria Towers, 6 Sunny Beach, 7 Ocean Speedway, 9 Autumn Plains, 10 Skelos Badlands, 11 Crystal Glacier, 12 Breeze Harbor, 13 Zephyr, 14 Metro Speedway, 15 Scorch, 16 Shady Oasis, 17 Magma Cone, 18 Fracture Hills, 19 Icy Speedway, 21 Winter Tundra, 22 Mystic Marsh, 23 Cloud Temples, 24 Canyon Speedway, 25 Robotica Farms, 26 Metropolis. |
| 0x800670B0 | gems picked up (count) | Seen. |
| 0x80069FD0 + n | orbs of level n (bit flags, byte) | Cheat ("have all orbs" = 0x0F). |
| level id vs n | n = [0x80066F54]; id = byte 0x80064994 + n | id - 10 is right for the first four levels only (see 0x80066F90). |
| 0x8006B084 + n | visited (byte, 1 = the level was entered) | The guidebook shows the level's name, and lets it be opened, only when set (0x8004F6F4); an unvisited level with id % 10 >= 5 is not listed at all. Set by the level loader (0x8001C77C). Synced by world/progress.c ('B'). Seen. |
| 0x8006AC84 + 32n | gem bits of level n: bit per moby index (the gem, or the container it came out of) | Set by AddGem. The level load counts the level's gems again from these bits and moves the total by the difference (0x8001D340: total += counted - [0x8006AC04 + 4n]; [0x8006AC04 + 4n] = counted). So merging only the gem counts is undone when the level is entered. From the decomp; the 161-vs-251 split seen by the user fits it. |
| fixed moby +0x3B = 0x7D, +0x50 = gem value | The level loader counts the bit at this moby's index when the index is below 256. Valid values are 1, 2, 5, 10 and 25. This maps both loose gems and gem containers. From the recompilation at 0x8001D0BC–0x8001D180 and confirmed against saved RAM dumps from Glimmer and Sunny Beach. |
| 0x8003CCB4 | LevelPercent(n): 100 * (gems + 200 * orbs got + 500 * talisman) / (100 * gem target + 200 * orb count + 500 for talisman levels) | Gem target byte 0x800647F4 + n (x100), orb count byte 0x80064834 + n. Called by the guidebook; the mod calls it too. |
| 0x800648D4 + n | Complete orb mask for level n | All 29 bytes in the archived Idol Springs dump `again17004-2533.bin` match (1 << orb count) - 1 and the complete save's orb flags. The completion commands use this mask. Verified offline only. |
| guidebook pages | 3 pages (worlds): entry counts bytes 0x80066E60 (9, 12, 7), first entry bytes 0x80066E64 (0, 9, 21), level indices in guidebook order bytes 0x80063EA0 | Name of level n: pointer 0x800649B4 + 4 * (32 * [0x80067118 language] + n). From the decomp (0x8004F6F4). |
| 0x8006702C | total orbs (byte) | Cheat. |
| 0x8006B264 + n | talisman of level n (byte, 1 = have) | Cheat; writing these mid-level is taken without trouble (progress sync test) (Scorch's is listed as 0x80069273, likely a typo for 0x8006B273). |
| 0x80064682 / 0x80064686 / 0x8006468A | swim / climb / headbash learned (u16) | Cheat. These are the paid flags of Moneybags entries 4, 5, 6 (below). Value 2 means unlocked without paying: the game's own button code writes it at 0x80054540, and the load that takes purchases off the gem total only counts value 1 (0x80076C68). The mod's "Unlock abilities" cheat writes 2 (**Seen** solo and in a pair, gem total unchanged). |
| 0x80064670 | Moneybags table: 37 entries of { s16 price, s16 paid } (data label `flags`), then a u16 at 0x80064706 | Paid = 1. Prices from game.data.s: 200, 100, 200, 100, 500, 500, 1000, 400, ... Entry 3 (0x8006467C price 100, 0x8006467E paid) is Glimmer's bridge. Paying: dialogue opcode at 0x8003A6C4 checks [0x800670CC] >= price, then writes paid = s5 and takes the price off 0x800670CC (nothing else). 0x80019800 walks the table (paid 1: refund the price; paid 0: set 1). Writing the flag and taking the price off by hand, then reloading the level gives the paid state. From the decomp; the flag write and the merge were seen in a two-instance test. |
| 0x8006B084 | levels unlocked | Cheat ("all levels": 0x0101 with a 50000F02 repeat). |

## Code we hook

| Address | What |
|---|---|
| 0x8004C620 | jal DrawSpyro in the object pass; patched to our stub at 0x8000FE00 (spyro_mp.c). |
| 0x8004C3D4 | MarkCollected(moby): sets the collected bit, adds +0x53 & 0x7F to 0x80066FB0. Called for gems and for killed enemies. |
| 0x80041538 | MobyUpdateSector(moby, flags). Bit 2: sector = (x>>13) + ((y>>13)<<5); if it differs from +0x34 (and +0x34 >= 0) it walks the old bucket list to unlink the moby, then pushes it on the new one. The walk (0x80041634) has no end check: a moby not in its list makes it spin forever. That was the multiplayer freeze (freeze dumps: pc 0x80041634, a2 = 4, v0 = 0). Called with flags 2 from 0x8003BE04 (per-moby update 0x8003BB14). |
| 0x80067108 | total talismans (u32) | Kept apart from the flags at 0x8006B264. The native award (0x80017064) sets the flag and adds 1; loading a save recounts it (0x80076B78, title overlay), adding the flag only for levels with a nonzero byte at 0x800648F4 + n. Elora in Autumn Plains (actor 4, type 0x16D, update near 0x800778E8) offers the Gulp fight only when it equals 14 exactly. Merging only the flags left it at 13 with all 14 talismans on both clients (**Seen**, live RAM 2026-12-23). |
| 0x8006B264 + 8 | Crush defeated | The native Crush reward (level_26, 0x80073060) sets the talisman flag of the current level, although 0x800648F4 + 8 is 0. Adding up every flag gives 15 (**Seen**). |
| 0x80039678 | AddGem(gem) (overridden by spyro_mp.c to announce spawned gems): value v = [0x80064428 + +0x49]; level gems [0x8006AC04 + 4 * [0x80066F54]] += v; 0x800670CC += v; colour into ring 0x80078218 + (0x800670B0 & 31); 0x800670B0 += 1; all-gems message 0x800676B8 = 0x78 when level gems == 100 * [0x800647F4 + level] and orbs/talisman not done; floats the value number (0x80038F90); MarkCollected on itself or its +0x3A owner; sets the owner's bit in 0x8006AC84 + 32 * level. Replicated by world/gems.c pick_gem; checked equal to a real pickup. |
| 0x80039334 | DropGem(parent, flags, position, target): type-1 spawn through the active overlay function at [0x800670B4], then initializes state 2, colour from parent +0x50, appearance and velocity. Glimmer's breakable calls it at 0x80073A54 with all three optional arguments zero. The routine dereferences the allocated pointer before checking it, so callers must check capacity first. From the decomp (`mobyutil/func_80039334.s` and Glimmer's moby update). The mod calls it with flag 1 for a toss independent of the receiving player's attack. Seen in OpenPete creating a physical green gem on both instances from Glimmer basket 191 and Sunny Beach vase 78. |
| 0x80066FD4 / 0x80066FB4 | Next dynamic moby slot / allocator limit. Allocation at 0x80041290 returns zero if next equals limit minus one 0x58-byte moby. From the decomp (`asm/updatemobys.s`). |
| 0x80066F54 | current level index n (for the per-level tables) | Disassembly of AddGem. |
| 0x8004132C | Despawn(moby): unlinks from its bucket, sets +0x48 (see above). Callers include 0x80016F84, 0x8001D1D4, 0x8003CAC0, 0x800533F8, 0x80053414. Gem pickup reaches it from 0x8007D5F0. |
| 0x80015784 | after the camera matrices are built (widescreen hook). |
| 0x80043858 | ListMobys: hand-written moby pass. Walks [0x80066F14] by 0x58 (skips +0x48 < 0, stops at 0xFF), culls (zone, distance) and lists the visible ones; writes +0x4D. Draws nothing itself. |
| 0x80044504 | DrawMobys: draws what ListMobys listed. Calling ListMobys + DrawMobys with 0x80066F14 pointing at a small array of our own draws just those mobys (used for remote Sparx). | In OpenPete: (1) the copied mobys must live in guest_alloc memory, since the engine refuses mod writes below physical 0x10000 (the old kernel-RAM spot reads back as zeros); (2) ListMobys puts Sparx (class 0x78) in the animated record queue (polybuf end - 0x1000, stride 0x44, moby pointer at +0x40) with drawn verdict +0x4D = 2, like the local Sparx; (3) the native renderer replaces its record copy on a second cull in the same tick and its regular draw hook drops appended records, so the engine's moby_cull_append (mod API 15) adds the second cull's records to the list. Seen in OpenPete with two instances, December 2026.
| 0x80048F04 | DrawFlame: draws Spyro's flame breath from the flame state at 0x8006AA1C. Only reads it (no damage). Found by NOPing each object-pass call (jal at 0x8004C644) while flaming: only this one removes the flame. |
| 0x8006AA1C | flame state: +0/+4/+8 flame origin x,y,z (s32, near the mouth); +0x20 8 bytes = frame of each of 8 flame parts (0 = none); +0x28 8 bytes per part; +0xB0..+0xC3 rotation matrix. DrawFlame reads only these. +0x98 = m_IsFlameActive (from OpenPete `games/common/renderer/flame.c`, FL_ACTIVE): DrawFlame ignores it, but OpenPete's native renderer redraws a flame record at present only when it is set, so a second flame drawn through `api->call` needs it set too (read in the source, fix not yet seen in a running game). A burst lasts ~0.6 s: +0x20 counts up (05030406.. -> 1d1b1c1e -> 0). Seen; written by 0x8002F174..0x8002F3F4 (Spyro's flame code). |
| 0x800422CC | inside DrawSpyro: when flame byte +0x9A (0x8006AAB6) is set, copies Spyro's model rotation in camera space (0x14 bytes) into the flame attach matrix +0xB0. Spyro's flame code (0x8002FC20) sets +0x98 and +0x9A together. So a ghost drawn with +0x9A clear keeps the sender's matrix, built from the sender's camera: its flame points the wrong way. Fix in spyro_mp.c (write_flame_active). From the decomp (`asm/spyrodraw.s`); the in-game look not yet checked. |
| 0x8002365C | TerrainAnimFlags(id, and, or): for every terrain animation entry (lists at 0x800681D4, 7 x {count, pointer}) whose byte 0 == id: byte 1 = (byte 1 & and) \| or. (id, 0xFC, 0) starts it playing. | Handwritten, `asm/environment.s`. |
| 0x80023710 | TerrainAnimFrame(id, frame, skip mask): byte 2 = frame for entries of that id. | Same file. |
| Colossus (level 13), Yeti type `0x11A` | Moby state 0 checks the defeated byte `0x80066F44` before testing local Spyro against the room trigger. A set byte restores terrain animation 2 at frame 38, the linked actors and the collected state. The room trigger instead calls `0x8001F24C` to request camera mode 9, then later stages drive the local Spyro. | NTSC-U `level_13` dispatch at `0x80070660`, restored branch at `0x80081CA4`, room trigger at `0x80081E68`–`0x80081EC8`, completion writes at `0x800825C0` and `0x800827CC`. From overlay assembly and generated C. Two-player verification pending. |
| Colossus Yeti links and rock playback | AI words at `+0x24`, `+0x28` and `+0x2C` index linked fixed actors. The restored branch writes state 6 to the first two, then clears those links. Native live playback starts with `TerrainAnimFlags(2, 0xFC, 0)` at `0x800821CC`. | Overlay assembly. The owner's hang dump captured linked actor 69 (type `0x21`) with state 6, bucket index 306 and an empty bucket 306. The trace ended in Despawn's bucket search at `0x8004134C`, called from `0x800838E0`. Keep linked actors out of object and despawn replication so the restored branch can reuse them. |
| In-game letterbox | `0x80067100` requests bands. `0x8004D604` animates the height at `0x8006701C`. The camera update sets the request in scripted modes 9 and 10. Several overlays also write it directly. | NTSC-U `camera.c`, `drawutil/func_8004D604.s` and overlay moby assembly, including Hurricos `0x8007C25C` and Aquaria Towers `0x800794F4`. Static verification. |
| Hurricos (level 21), type `0x38` | Diode AI word at `+0x44`: phase 2 forces the local Spyro's placement animation (writes `0x10000002` to `g_Spyro+0x20C` and calls `0x800328E8`). Phase 3 seats the diode, updates its linked objects and plays the gate's terrain animation. | NTSC-U overlay `level_21`, `0x8006F944`, `0x8007C1F8` and `0x8007C5D4`–`0x8007C758`. The owner verified two-player crossing before filtering the placement phase and free control for the other player after filtering. |
| Aquaria King Flippy and electric barriers | King 189 (0xA4) starts the rescue via fixed actor 211. The six children are 269, 270, 258, 264, 259 and 260 (0xA1) in tower order. The 15 barriers (0x1C2) store five locally spawned 0x1C1 pointers at AI +4 through +0x14 (0x8007D5A8–0x8007D670). Cleanup calls Despawn on each at 0x8007D844. | Paired test with swimming and flood enabled, native talk and positioning at each child. Guest alone cleared all 15 barriers on both and both received bit 1. Alternating host 269, guest 270, host 258 overlapped rescues. Guest hung at 0x8004134C, RA 0x8007D84C. Guest hang RAM (run.Fs598H) had base 0x80189AA4, end sentinel 308, barrier 239 AI +4 = 0x801905E4 (slot 312, type 0) matching host D450 and guest A0. The generic W receiver writes these AI words. Do not treat them as portable pointers. |
| Aquaria superflame | Gate 142 (0x1D3) AI +0x64 requires 14. The mod supplies the HUD kill count during updates. Underwater shots are 0x1F8 (0x8007E950), damage calls at 0x8007EAE0 and 0x8007EB38. | Paired runs with HUD count set to 14 and Spyro positioned across the gate activated the 2400 timer. Injected Circle while aimed at type 0x9C actor 150. Both saw 150 removed in one run. A separate trace saw 0x1F8 on the shooter only. The mod sends type 0x1E3 exclusively. |
| Aquaria Hunter route alias | 216 and 217 share AI 0x8019AF08, while 209–213 share 0x8019A7A4. The guide increments AI +0x4C at 0x80079238 and uses the previous target at 0x8007933C. Hunter AI +0x49 selects the ride. | NTSC-U paired trace (aqcheck/join-trace.log, f691) recorded a W packet for 216 replacing cursor 1 with 0 while 217 was local in state 11. In a separate run, state 12 persisted with cursor 0 and Spyro riding until timeout. Moving the spectator away allowed cursors 9 and 17 and shared orb mask 6. The test centered the rider temporarily during native ring checks at 0x8007D148–0x8007D17C. Host with mask 2 still selected dialogue 0, choice 1 and rode round 0. Completing it again kept mask 6 and total 2. |
| Aquaria switch pose retest | In paired NTSC-U RAM after completion, native +0x40..43 was 00 01 01 FF while remote was 00 01 00 FF. AI +0x16 also differed (220 versus 0) but is the native playback timer. | After matching +0x42, all three switches had 00 01 01 FF and state 2 on both clients. Alternated injected impacts, guest, host, guest. Visual confirmation pending. |
| Aquaria underwater shot replay | Level 22 spawn 0x800818C8 initializes AI velocity at +0/+4/+8, lifetime +0xC, phase +0xE and rotation +0x10. The update at 0x8007E9D0 recomputes velocity, tests its own travel segment and spawns same-type children in state 2. | Paired fixedwater run with gate count 14, positioning and Circle. The 44-byte F replay produced matching send/receive counts (9 guest and 3 host), no echo. Both removed shark 150 following guest shots. The earlier 0x1E3-only finding describes the pre-fix build. |
| Aquaria Hunter verification | Hunter AI +2 is the dialogue index. 10 offers the harder course, 9 is the final reply. Adjacent equal AI pointers belong to the last actor in each run, including 190/191, 209–213 and 216/217. | In hunterverify, guest completed 9 rings. Host received bit 2 while guest was in dialogue and selected 10 then 11, starting round 1. Both completed the 17-ring course concurrently with assisted ring positioning. Both ended on mask 6 and total 2. In postride the spectator received both orbs and spoke to Hunter. Dialogue 9 ran without boarding, with total 2 unchanged. |
| Aquaria barrier cleanup retest | Barrier AI +0x30 indexes the rescued child. AI +0x3C indexes the marker that opens the tower. Besides the five 0x1C1 beams, AI +0x18 holds a sixth effect (0x1D7), and +0x24 is a sound handle. See 0x8007D548, 0x8007D67C and 0x8007D7D0–0x8007D868. A previously active distant tower can stop updating with all six effects still live. | Paired lasttowers run, King accepted by host. Guest rescues 270 while host rescues 258, then alternating through 260. Both cleared all six children, 15 controllers and all spawned beam effects without a hang. Guest had the reward conversation. Host stayed in play. Both had mask 1 and total 1. Later Triangle near the king did not start a conversation in this simulation. |
| Script orders to the player, Spyro +0x20C (0x8006A1FC) | Bit 0x10000000 marks an order. 2 and 0x4000 lock the pad, 8 adds the offset at +0x21C, 0x10 and 0x20 force actions 0x14 and 0x12, 0x40 walks him to the point at +0x22C, 0x80 sets the action at +0x23C, 0x100 jumps to a point, 0x200 drops the carried item, 0x400 sets the position, 0x800 turns him in water, 0x2000 hides him (+0x260), 0x8000 skips his movement. 0x80030C94 applies them just before the movement, so a moveset can still read them in its own tick. Bits 1 and 0x1000 were not identified; 0x80030C94 does not test 0x1. Source: static NTSC-U code. A moveset that moved him under order 0x40 or 0x100 stopped the Aquaria submarine ride, seen in paired runs |
| Aquaria Moneybags submarine | Moneybags 201 (0x149), submarine 206 (0xA0), both local per client. States: 1 dialogue, 10 walk to the dock, 11 jump aboard, 12 turn, 13 ride of 300 ticks, 14 wait, 15 jump off. States 10 and 15 wait for the local Spyro to reach a point. With the old Crash and Mario mods, pairs got stuck in 10 or 15. After the mods obeyed the orders, 8 of 8 clients completed it. Spyro pairs always did |
| Aquaria sharks | Type 0x9C, update 0x80078058. States 0 and 1 patrol, 0xA chase, 2 swallow, 3 death. State 3 kills the local Spyro without checking who was caught, and animation 2 (+0x3D) locks the local pad in any state. AI +0x0C points to a turn word shared by a group: 135, 140 / 149, 157, 158, 159 / 150, 151, 152, 156. Streaming state 3 killed a distant partner (reproduced on the old build). `actors/shark.c` gives the shark to its victim and parks the copies. Verified in pairs with host and guest as victim, superflame damage injected during the chase and the swallow, and a disconnect during the swallow. Not tested with three players |
| Aquaria switch activation and paired replay | NTSC-U overlay 0x8007B5B0 and 0x8007B608–0x8007B624 test damage at moby +0x18 against 0x30000 and require AI +0x16 zero on this path. | Isolated host and guest with swimming enabled and positions injected. Writing 0x10000 to switches 203, 204, 205 (guest, host, guest) let native scripts complete. Both applied masks 1, 3, 7. Both ended in action 41 with plane zero. A separate guest death restored mask 3 and swimming. Attack delivery and camera untested. |
| Aquaria Towers (level 22), type `0x141` | At camera mode 2 the water switch calls `0x8003C310` to move volume groups in AI bytes `+0x05` through `+0x08` by signed Z offsets at AI halfwords `+0x0C` through `+0x12`. Its main terrain animation ID is AI halfword `+0x24`. On completion it searches `0x1C`-byte entries at `[0x800670D4]` (count at `0x80067124`), matches the group halfword `+2` against AI bytes `+0x18` through `+0x1B`, then calls `0x800238DC(entry id, 1)` to enable geometry. Group `0xFF` is unused. Completion sets moby byte `+0x48` to 2. | NTSC-U `level_22` at `0x80070A90`, `0x8007B6CC`–`0x8007B77C`, `0x8007BB60`–`0x8007BC24` and `0x8007BD8C`. Owner saw both water surfaces rise, but only the host could swim when the guest pressed the switch with remote-only replay. Local replay and completion handling need a retest. |
| Aquaria Towers first water switch | Fixed moby 203. It starts animations 1, 9 and 13, with 9 the main ID. Volume group 1 uses mesh IDs 95 and 123 through the table pointer at `0x800673D4`. In each mesh header, signed halfwords `+0/+2/+6/+8/+0xA` hold max Y, max X, top Z, min Y and min X in units of 16. The normal surface-swim action is `0x2C` via `0x800351D8`. | Both clients recorded the same raised mesh headers. In the two-player retest, the animation 1 entry in list 6 had flags 2 on both, but frame 0 on the guest and frame 1 on the host. A forced surface entry passed an isolated run at X 62,956, Y 56,218, Z 12,651 and failed in the two-player retest, repeatedly lifting the guest before it fell again. The forced entry was removed. The frame difference remains unverified as a cause. |
| Aquaria animation 1, list 6 | Frame 0 is dry, frame 1 is flooded. The animation toggles between frames on each start and updates 146 terrain collision triangles. Animation 9 starts the first fill, and the third switch reuses animation 1 to lower the first pool while also starting animation 11. | Native update at `0x80022B90`–`0x80022C94`, the three switch AI blocks, and paired Aquaria RAM dumps. The frames differed in 292 bytes of live triangle data. At X 61,715, Y 55,741, Z 12,647, isolated replay verified native swim from the bottom after adding the raised water probe, recovery to frame 1 after a repeated start, and a return to frame 0 and land locomotion after the drain. |
| Aquaria lower yellow bridge | Guest position X 53,443, Y 58,453, Z 11,623 lies outside the first fill's animation 1 collision triangles, whose X coordinates span 57,616 to 81,648. | Live RAM captured before the first switch. Bounds include all three vertices of the 146 triangles. After replaying the completed switch, a vertical probe sweep at bridge X/Y had no water hits. The same sweep hit water at X 61,443, Y 58,453, Z 15,360. After running the original switch script with the mod's water overrides disabled, moving the swimming Spyro back to bridge X/Y at Z 15,360 made him fall to Z 11,621 and resume land movement. |
| Aquaria second and third water switches | Fixed mobys 204 and 205 have main animation IDs 10 and 11. The second switch sets collision animations 2–5 to frame 1. The third sets 1 and 2 to frame 0 and 8 and 12 to frame 1. For the shared volumes 1 and 2, the third switch restores the original mesh height as it submerges the lower level. | Isolated run of the three native scripts. After the second switch the first and second pools gave water hits at Z 15,360 and 18,432. After the third switch both volume mesh heights returned to Z 2,048 and probes at the same XY hit solid terrain at Z 12,288 with water flag 0. A player already underwater needs no local water plane to keep swimming through the return route. |
| Aquaria second pool probe depth | With switch 204 complete and all five collision animations matching, the host at X 41,044, Y 48,203, Z 12,645 had a zero detected plane. The guest was swimming at plane Z 18,432. The probe from 0x1000 above Spyro could not reach that water. | Paired live RAM dumps. In an isolated replay at the host's exact coordinates, a probe origin 0x1C00 above Spyro detected plane Z 18,432. Native action 44 held Spyro at the surface on subsequent frames. |
| Aquaria native swim entry | All three switches use the position and facing from their AI `+0x30` guide and call `0x8001F524`. The signed AI halfword `+0x0E` selects `0x29` when less than −10,000, otherwise `0x2C`. Switches 203–205 have guide XYZs (62,956, 56,218, 15,360), (37,693, 51,579, 18,432), and (94,597, 48,067, 15,852). | NTSC-U overlay at `0x8007BAAC`–`0x8007BB10` and the three AI blocks in live RAM. The isolated first-switch script moved Spyro from the captured bridge to the first guide in action 44 with water plane 15,360. At switch 205 the live guest was in action 41 with no surface plane. No native surface hit at X 89,380, Y 48,672, Z 10,570. In an isolated replay the native transition from that point reached Z 15,852 and retained action 41. |
| Aquaria switch completion and room geometry | Native completion of the animated path requires the AI halfword `+0x16` to reach 220. Mesh headers from `0x800673D4` provide XY footprints for the enabled and raised groups. The connected footprints around each swim guide distinguish the three entry areas. | The timer check is at `0x8007BB3C`–`0x8007BB54`; completed native switches reached 220 in live dumps. Group assignments and mesh bounds came from the live Aquaria dump before the first switch. With a 1,024-unit seam margin, each captured failure position belongs to its own switch's component only. The first includes the lower yellow bridge via group 7, mesh 51. |
| Aquaria underwater locomotion in place | `0x800351D8(0x29)` starts the native underwater state without writing a destination. The third chamber is fully submerged and swimming there can have a zero surface plane. The switch's cutscene exit can retain local XYZ by passing `g_Spyro` as the position to `0x8001F524` at return site `0x8007BB14`. | Live host on the elevated east platform at X 101,030, Y 47,952, Z 11,620 had action 38 and water plane 0 after switch 205. The guest had action 41 and plane 0. An isolated completed-switch replay at the host's position kept action 41 and XYZ 101,029, 47,952, 11,619. The final chamber envelope includes that platform and uses the Z 32,768 ceiling found in native probes and collision meshes 30 and 92. |
| Aquaria respawn and switch appearance | In a local death reload `0x80067008` rolls back while the level remains 22. Native completed buttons end with moby `+0x3C` and `+0x3D` both 1, `+0x3E`–`+0x40` zero and `+0x4A` zero. The main surface animation restarts at frame 27 on native completion (`0x8007BB1C`). | Live paired dumps distinguished native pressed buttons from remote replicas, which had logic state 2 but pose 0 and `+0x4A` still 0x10. In an isolated death the level tick rolled from 165 to 16. The restored first switch recovered the pressed pose and water mesh Z 15,360 from the retained stage mask. After the final stage the isolated player kept action 41 when moved from the eastern platform to the first pool. |
| Aquaria submarine dock water | Both pools flanking Moneybags keep a surface at Z 14,336. The deck at X 70,922, Y 14,213 is dry at Z 15,360. Exclude the dock from forced immersion after switch 205. | Isolated native probes at 0x8003EE84 returned 14,336 with water flag 4 at the guest position (66,364, 16,879) and submarine (73,216, 18,790) with both masks 3 and 7. A 1,000-unit grid around the dock confirmed the extent. Live guest action 41 at Z 16,581 with plane 0 reproduced in the uncorrected multiplayer build. |
| Aquaria talisman and return portal | Seahorse 225 (0xA1, AI byte 0 = 3) links switch 205 via AI +0x3C. Native 0x80078F44 leaves state 3 only on switch state 1, via the reset at 0x8007CF98. Switch state 2 skips that transition and selects StartDialog(3,4) instead of (0,1) at 0x80078E34. Portal 202 (0x1AA) checks the talisman at 0x80075B7C. | Paired talhost logs showed NPC state 4 and no talisman after a restored fill. After the fix, talok (host initiator) and talprior (guest initiator after network fill) both reached NPC state 1, talisman byte 1 on both clients and portal state 2 at Z 17,408 with timer 40. Native dialogues and portal updates ran with injected positions, pad input and switch progress. |
| Aquaria previous greeting | A pre-fill conversation leaves AI +5 of actor 225 at 0xFF. Restore 1 once on the final fill if the talisman is missing. | In talagain the host finished the early dialogue, returned after the guest fill and never received the talisman even with Triangle inputs. In talrepeat the host spoke early and was back by the NPC when the guest fill arrived. The reward conversation ran and both clients reached talisman 1 and portal state 2. |
| Aquaria Moneybags submarine | Moneybags is type `0x149` (moby 201). His AI word `+0x34` links the submarine of type `0xA0` (206). The submarine spawns a second moby of the same type at `0x8007899C`–`0x800789BC`. The route and landing guide are pointers at Moneybags AI `+0x38` and `+0x40`. His purchase is entry 1. | Live NTSC-U RAM after the two-player reproduction showed the fixed and spawned boats at the far dock in both clients. The Moneybags script writes the local Spyro position at `0x8007BE4C` (boarding during replay), `0x8007C6B4` (passage) and `0x8007C99C` (disembark). The landing guide resolves to X 97,679, Y 42,629, Z 20,634 for its first endpoint, with the local water exit near X 98,800, Y 48,770. |
| Aquaria Hunter manta ride | Hunter is type `0x14E` (moby 215), the manta is `0xAC` (213), and the manta AI word `+0x14` links the route controller of type `0xA1` (217). The paths reference the 26 targets of type `0x152`. | Live NTSC-U RAM and overlay. Hunter boards the local Spyro at `0x8007CD60`–`0x8007CE60` and disembarks via `0x8001F524` at `0x8007CF90`. The manta reads the local Spyro position at `0x8007B1BC`. These objects belong to the separate Hunter challenge. |
| Colossus hockey | The hockey coach is moby 19, type `0x10F` with AI byte 0 equal to 5. AI words `+0x5C`, `+0x60` and `+0x64` link fixed actors 20–22. AI `+0x68` points to the spawned puck of type `0x153`. The duplicated rink actors retain their parent's index at moby `+0x3A`. | NTSC-U Colossus RAM and overlay. Type dispatch `0x800705CC`, puck spawn `0x8007A498`, local HUD mode at `0x8007B1FC` and `0x8007B3F4`, native transitions via `0x8001F524` at `0x8007AEF4` and `0x8007C2A8`. The starter runs the match until a teammate scores. The scorer consumes the goal locally. Rink snapshots exclude the coach, pointers and setup copies. |
| 0x8007DED0 | Glimmer (level_11 overlay): Moneybags' AI case. Under 10 ticks into the level with entry 3 paid: TerrainAnimFlags(1, 0xFC, 0), TerrainAnimFrame(1, 58, 0) (the bridge out at once), +0x49 = 1, Despawn(himself). After a live payment (0x8007E090, when [0x80067ED4] & 2): TerrainAnimFlags(1, 0xFC, 0) (the bridge animates out), +0x48 = 91. The bridge is terrain animation 1. | Recompiled C, `generated/level_11`. Not yet seen on screen from the mod's call. |
| Glimmer gem lamps | Class `0x21C` updates the owning big gem's lamp mask at moby +0x49 (store at `0x80079AF4`). Big gems (class `0x40C`, fixed indices 25 and 28) in state 0 start the local camera sequence via `0x8001F24C` when the mask is 0x3F (call at `0x8007AA5C`). The sequence drives the subsequent gem states. | Recompiled `level_11`. Both gems were in state 3 with mask 0x3F on both clients after the reported cutscenes. |
| 0x800175A4 | PauseOpen: state 4, substate 0, plays the pause sound. Called by gameplay on Start; the mod calls it to reach Save Game and Exit Level. |
| 0x800176A4 | Pause (state 4). Substate 0x800698F0: 0 opening (timer 0x800698EC to 0x20), 1 main page, 2 closing (timer to 0x11, then the action), 3 guidebook. Row 0x800698F4; page 0x800698F8: 0 main, 1 Save Game, 2 Options, 3 Sound, 4 the Quit Game? confirm. Rows (label table 0x80063A9C): 0 Continue, 1 Guidebook, 2 Save Game, 3 Options, 4 Sound, 5 Exit Level (Quit Game when 0x80066EE4 is set, a homeworld; hidden in Glimmer before Summer Forest was visited). Cross on the main page: row 1 substate 3, row 2 page 1, row 3 page 2, row 4 page 3, row 5 substate 2 (or page 4 in a homeworld). Closing with page 0, row 5: Exit Level (0x80019928(-1), or 0x80019230 for ids ending in 6); with page 4: 0x8001A6F8. In the pause assembly at 0x800183D8–0x80018424, boss ids 26 and 46 pass 5 and 9 respectively to 0x80019230; other ids ending in 6 pass 13. After this call the boss path writes 1 to 0x8006991C and 0x800698FC and clears 0x80066EEC. These boss-path details are from the decompilation, pending in-game verification. The direct regular call was seen in Idol Springs: state 0 entered state 7 and headed to Summer Forest without state 4. Writing what cross writes once substate is 1 works (seen: Save Game page and Exit Level). |
| 0x8001A6F8 | QuitToTitle: state 9, which fades and goes to the title (to the homeworld instead when lives < 0). Called directly from gameplay it goes to the title (seen). |
| 0x8004C534 | the object pass: 0x8001B3E4, ListMobys, DrawMobys, 0x80046FD8, 0x800499D4, 0x8002B078, DrawSpyro x2, DrawSpyroShadow, 0x80048F04. |
| Spyro +0x260 | Hidden. Set by bit 0x2000 of +0x20C. The object pass (0x8004C534) then skips DrawSpyro, his shadow and his flame. The Fracture Hills plant clears it when it spits, so killing it earlier leaves it set. The mod publishes it as `visible` = 2 and draws the partners itself while the local Spyro is hidden. | **Seen** on both clients |
| 0x80077E3C / 0x80079878 / 0x80079CA8 | Title overlay card line, menu sprite and save-file thumbnail. The save percentage sprites return to 0x8007C8F4 in the title draw routine after the thumbnail call. From the title overlay assembly and the thumbnail row observed in an online title test. |
| Title menu frame | Sprites 1 and 2 are the left and right 160×104 halves of the frame. Their 8-bit texture data starts at VRAM word positions (512, 352) and (640, 352). Both use the palette at (512, 510). | NTSC-U sprite table at `0x80063F44` and draw calls at `0x8007C2A8` and `0x8007C2BC`. Confirmed by exporting the texture from an isolated title VRAM dump. |
| Title screen Spyro | Moby class 0 of the title scene, not the player model. The scene numbers its own classes, 0 to 8. | Each class hidden in turn with `--hide-classes`; recoloured in game. |
| Title menu tint | The translucent rectangle has a stable bottom at screen Y 100. The two frame sprites start at screen Y 4, so a lower rail spanning texture rows 95–98 covers that edge. | NTSC-U title draw at `0x8007C288`–`0x8007C2C0` and the rectangle emitter at `0x80079804`. |

## Memory cards (runtime, not the game)

The runtime's `memcard.h` has `memcard_export_raw(card, dst)` /
`memcard_import_raw(card, src)` (128 KB images), `memcard_rebind_path(card,
path)`, `memcard_reload_bound()` and `memcard_debug_info(card, &path, ...)`.
Card files: `.build/games/spyro2-ntsc/project/saves/card1.mcd`, `card2.mcd`.
The title reads card 1 at the card step (phase 0, substate 2 to 4), so a card
swapped before that step is the one the game loads.

The game uses block 0, frame 63 (+0x1F80) to check whether a card is writable.
The oracle recipe `oracle-card-full-save-clock.conf` documents the probe. In
a two-instance multiplayer test, the only bytes changed on the second test
card were within that frame, before the first normal emulation tick. The
session card is installed during mod entry and allows this probe in memory.

## PC save flow

| Address or data | Use |
|---|---|
| 0x80067E04 = 1, 0x80067E0C = 13 | Idle PC title menu. The native title update at 0x8007A478 skips its card state table for substates >= 13; the native frame is still drawn. The native start animation reaches the card branch after the player presses Start. |
| 0x8007644C, 0x800769BC, 0x800771FC | Title overlay reset, decode save record (a0 points to the 0x600-byte record), and start transition (a0 = 1 for the opening movie, a0 = 0 to resume the decoded level). Native New and Load call these from 0x8007AB00 and 0x8007BC68–0x8007BF08. |
| 0x800698BB | Permanent superflame flag. Read by the flame code at `0x8002FE40` and `0x80030094`. The native new-game reset clears the adjacent byte `0x800698BA` and leaves this flag set. The save decoder restores its own value at `0x80076A8C`. PC New Game without the completed template explicitly clears it. |
| Save record offsets | `+0x00` is the resume level, `+0x50` holds 32 talisman/level flags, `+0x70` holds 32 orb bitfields, `+0xB8` holds 39 `{s16 cost, u16 paid}` entries, `+0x154` holds the 20-byte extras table, `+0x168` holds 32 gem totals as halfwords, and `+0x1A8` holds the 0x400-byte collected-bit map. | Native decoder `0x800769BC`–`0x80076CCC`; counts and Moneybags entries checked against a complete NTSC-U card. The 100% developer start uses this codec and resumed in Summer Forest in a host and a joiner. |
| 0x800145AC / 0x800176A4 / 0x80077E70 | Native pause draw, update, and save menu body in title overlay 34. With game state 4, substate 1, page 1, pause row 0 starts its CD load (0x80017BE4–0x80017C48). Row 1 waits and initializes the overlay, row 2 calls the save menu body at 0x80017C9C, and row 3 starts restoring the level overlay and VRAM. PC Save drives the same loader and replaces just the menu body; it hides native pause drawing. The separate 0x8004DE1C path loads another overlay and does not provide the save codec. |
| 0x8007677C(record), 0x800766A0(record) | Save overlay serializes live progress and creates an empty, settings-only record respectively. Formats and checksums from the native calls at 0x80078E4C and 0x8007887C, plus `mods/mod_save_desc.c`. The native one-block file uses the 0x200-byte game header at 0x8006410C and 3 x 0x600-byte records. |

The native story autosave at 0x800709FC exits before probing if
0x80067E20 is clear or 0x80067E28 is negative (overlay assembly at 0x80070A38).
PC Join leaves those values clear/negative after decoding. Local Load and Save
populate the active slot and the three expected timestamps at 0x80067E54.
The autosave check at 0x80076674 matches the selected timestamp to the record
word at offset 0x0C. That word identifies the record, while 0x5A8 is the byte
sum used to validate its contents.

## Glimmer checkpoint tutorial (level 11)

The generated NTSC-U Glimmer overlay dispatches type 0x110 at 0x8007057C.
Two Glimmer captures identified fixed moby 27 with AI word 0 masked by
0x00FF00FF equal to 3 (the check at 0x80073E70–80). Moby 173 has value 5.
The first conversation checks 0x8003A98C before StartDialog at 0x800743B0.
The post-zap continuation tests AI +0x1D at 0x800746C4 and calls StartDialog
directly at 0x80074718, then enters state 11. Keep the entire tutorial actor
local. The overlay checks and writes its seen bit at 0x80073DD8–0x80073E50
and 0x800743BC–0x8007442C using the moby index in the collectible table.
Level index 1, bit 27 at 0x8006ACA4 belongs to this tutorial. Verified actor
selection and bit isolation in replay. Live two-player follow-up pending.

## Idol Springs multiplayer (level 12)

Static evidence from NTSC-U `level_12/moby_update/func_level_12_80071080.s`
and the generated overlay C. The owner confirmed both quests working in
multiplayer on 2026-12-19 before the general Triangle and Glimmer changes.

- Type 0x121 (dispatch 0x800712C0) has AI words +0 and +4 indexing the
  linked idol and type 0x122 controller. The controller reads the HUD count
  from AI +4 (s16) at 0x8007E46C/490 and writes it to 0x80067084 in HUD mode
  2. It tests AI +6 (s16) for six at 0x8007E350. Dancer phases 1, 2 and 5
  follow the first increment (0x8007D5C8), phase 5 follows the second
  (0x8007D888). Regeneration decrements both at 0x8007D990/994 before
  phase 6. At the OctDistance call returning to 0x8007E2B8, s3 is the
  controller and s1 its AI. The mod recounts before the native tests.
- 0x8007E388 starts the camera via 0x8001F4A4 (camera +0x168 becomes 10).
  0x8007EBF8 moves Spyro via 0x8001F524 after setting the reward NPC's
  AI byte +5 to 2. Puzzle calls to that relocation function occur at
  0x8007F3D8, 0x8007F7D4, 0x8007FA8C and 0x80082E68. Return addresses
  are call PC +8. The 0x80082DAC path follows the adjacent tile checks.
- Both live 6/6 captures on 2026-12-19 showed controller 215 in state 7.
  Its 0x28-byte AI links at +0x20 to NPC 247 (0x232), in state 2 with
  AI +5 zero on both clients. Level code 0x8007EAF8 enters NPC state 2
  and 0x8007EB70 queues AI +5 = 2 before relocation. In state 2 the NPC
  checks 0x8003A98C at 0x80083130 then calls StartDialog at 0x80083144.
  Main code 0x8003AC08–0x8003AC88 accepts Triangle (0x800683A4 bit 4)
  or a queued talk and clears +5 before returning success. A rejected
  StartDialog therefore loses the queue. Zero still permits manual talk.
  These transitions are from disassembly.

### Worker gates

Both closed-door captures from 2026-12-19 had idol 136 gone, worker 204
in state 0x5F and terrain ID 0 stopped at frame 0 on lists 2, 4 and 6.
Workers 204–208 (0x11C) link to their idols at AI +0 and control terrain
IDs 0–4 via AI +0x10. The overlay swaps assignments at 0x8007A858–9C.
The hammer starts playback at 0x8007AD20. The restored branch at
0x8007A900–1C starts playback then sets frame 13. The tracks in the
captures advance to stop 15, except ID 1 on lists 4 and 6 stops at 14.
Another start advances back to 0. See the frame lookup at 0x80022BC4.
Replay checked all five IDs, including stopped and duplicate updates.
The original duplicate trigger was not captured. Live retest pending.

Workers, from disassembly and confirmed at runtime on 2026-12-27:

- Worker 204 has idol 136, 206 has 143 and 208 has 134 (type 0x11D). 205 has
  139 and 207 has 135 (type 0x126), which carry him in state 7.
- The idol frees him by writing 10 to worker +0x49. Type 0x126 does it once,
  on the tick it reads the flame (0x8007FC40), and enters its state 4. Type
  0x11D does it at the end of its death (0x8007C35C or 0x8007CC98).
- State 7 (0x8007BB08) only ends with that 10. It continues through 8, 9 and
  0x63 to 0x5C, 0x5A/0x5D (walk and jump), 0x5B (hammer), 0x5E (gate moving),
  0x61 (walk off) and 0x5F (done). State 0x60 is the restore on load.
- The route cursors follow the AI block and fit in its inferred size (212
  and 256 bytes for 205 to 207), so they travel with the snapshots.
- With the partner closer to the worker than the attacker, both copies stayed
  in state 7 for good and the gate never opened. Reproduced with real flame at
  205 and 207, in both roles. `idol_free_workers` repeats the signal in every
  game. Retested on all five workers, and with a late join on 204, 205 and 207.

### Fishing and late joins

Read-only captures of two NTSC-U games on 2026-12-19, checked against
the level 12 moby update assembly. The observed values predate the fix.

- Foremen 268, 267, 269 (type 0x124) have AI byte 0 equal to 3, 4 and 5.
  Their prerequisites are bytes 0x8006ABF8, F9 and FA. At 0x8007EDD8
  missing the first flag hides 267 in state 0x60. The hand-off at
  0x8007F464 sets +0x4C to 0x20, clears +0x48 and calls 0x80041538.
  Both clients had 267 hidden, with the first flag 1 on host and 0 on
  guest. Platform 176 was complete on host and unsolved on guest.
- The fishing foreman links to 224 at AI +0x34. 0x8007F684 starts
  dialogue, state 2 resumes it and 0x8007F7D4 places the accepting player.
  Yellow and fishing completion share 0x8007F3D8. The type 0x1E5 tile
  toggle calls sound at 0x800827D4. Types 0x223–0x228 compare Spyro
  +0x144 against the tile at 0x80082B1C and link at AI +4 to the six flags.
- Moby 224 (0x404) has six tally halfwords at AI +0..+0xA, four good
  and two red. AI +0x10 is 10. AI +0xE is the mouth cycle, with phase 2
  accepting fish. Both clients had 3/10 and phase 2. Terrain animation 8
  was stopped (flags 2) at frame 0 on host and 5 on guest across lists
  2, 4 and 6. The controller checks animation 8 at 0x80081F70 and
  advances it at 0x80081FE0. Completion clears phase and state at
  0x80082094/9C. Local throw sound returns to 0x8008128C. The tally
  increments at 0x8008199C before the sound returning to 0x800819F0.
- Fish 216's AI occupies 0x30 bytes. Its AI +0x10 points to the shared
  reservation (0x8019835C in both captures), and +4 points to the route
  four bytes later. The next fixed allocation is 0x110 bytes away.
  0x8008097C–0x800809C4 requires a zero word to reserve a phase-1 fish.
  Phase 2 holds the fish pointer with bit 0 set until 0x80080F0C.
  Earlier captures 1,795 ticks apart showed a stale 1, all 17 fish
  in phases 0/1 and both players at 5/10. A 1 during flight is valid.
- At 0/10 both live games had two phase-2 fish at waypoint 9, with
  no active route. Fish 272/273 had AI +0x2C timers 300/132 and fish
  274/276 had 900/732. A later capture showed one waiter and active
  jumps. At 0x800809BC the timeout starts at 1200. 0x80080EF4 calls
  0x80037EF0 to subtract 0x80067018 (2 in these captures). Nearby
  contenders check ownership at 0x80080C38 and can overwrite it at
  0x80080F18 on every update. Expiry returns the fish to phase 1.
  The exact frame of spontaneous recovery was not captured.
- The native phase-3 route update checks result 0x8000 at 0x80080FF0
  and enters phase 4 at 0x800810BC after player and controller checks.
  There is no second airborne-fish check in that branch. One prior 2/10
  multiplayer capture had fish 251 and 270 in phase 4 at waypoint 0.
  This does not establish how often overlaps occur in single player.
- At 4/10 both live clients had fish 277 (last fixed moby, AI 0x80199760)
  in phase 4 below Z -71000000, still holding the reservation. AI +0xC
  indexes 16-byte waypoints starting at route +12, with count at route +0.
  Point 0 was (121395, 75971, 11653). AI +0x16 and +0x18 are speed
  and vertical velocity (halfwords). Level code 0x80081298–0x8008151C
  applies gravity and tests proximity to advance. No next allocation
  exists to infer this fish's 0x30-byte AI length.
- Foreman 268 checks moby +0x49 at 0x8007EDA8–0x8007EDC4. Value 1
  hides him. The native departure path writes it at 0x8007F42C–0x8007F4A0.
- Level 12 reads fish moby +0x18 bit 16 at 0x80081194 during phase 4.
  Local flame contact sets up the launch using Spyro's yaw, then enters
  phase 5 at 0x80081294. Mouth contact enters phase 6 at 0x800816B8.
  After the tally increment, 0x800819F0 returns the fish to phase 1.
  Two live 2/10 captures showed mouth phase 2 on both clients but fish
  251 in phases 3 and 4 at different waypoints. The contact sequence
  comes from assembly.
- Camera assembly: 0x8001F1E4 writes the requested mode and argument at
  camera +0x168/+0x16C. 0x800216D8 enters the selected mode and writes
  +0x4C. The /tp path requests mode 0 and enters it after moving Spyro.
  Visual verification of the new camera and terrain behavior is pending.

## Colossus hockey (level 13)

NTSC-U level_13 moby_update and hud_update, checked against isolated two-client logs.

- Coach 19 phase +0x49 = 2 for timed practice or 5 for versus. AI +4 choices
  1 and 8 enter those challenges (0x8007B1D8, 0x8007B39C). HUD mode
  0x80066F30 = 1 or 2. Player goals 0x80066FEC, CPU goals 0x80067084,
  clock 0x8006708C starts at 7200. See 0x8006FF98 and 0x8007B1FC–B46C.
- Coach AI +0x5C and +0x60 index the two goalies (CPU score first,
  team score second), +0x64 the skater. Fixed types at 20–22 are 117,
  113, 117 hex. AI +8 and +C are local puck and setup-copy pointers.
  Goalie +0x35 counts goals, +0x36 latches a goal (0x8007FA18–FA70).
  Skater moby +0x18 bit 0x10000 triggers knockback state 9 (0x8007DAEC–DBBC).
- Puck states 1 and 6 attach to local Spyro. State 2 aims with local
  camera and target AI +C, then state 3 carries the computed shot
  (0x80082BDC–83118). AI +0..8 velocity, +0x10 timer, +0x12 angle,
  +0x14 pickup delay, +0x16 local sound handle. State 5 is CPU possession.
- Injected coach choices, score and skater hit reproduced across two clients.
  An injected state 2 shot followed the same X trajectory on both clients.
- A goalie sets AI +0x36 to 1 after the coach update. The next coach
  tick consumes it (0x8007AD60–ADF8) and enters state 0x5D. That state
  calls the local camera at 0x8007C064, then 0x8007C18C or 0x8007C2A8
  relocates the player. Hand off the unconsumed goal once, before that tick.
- At five team goals the coach writes phase 4 or 7 and sets bit 0 or 1
  of 0x80067148 (0x8007AA68–AABC, 0x8007ABCC–AC10). Orb pickup sets
  0x80066FF0 and the permanent byte at 0x80069FD3 (0x80072140–219C).
  StartDialog calls 0x8003A0D8, which checks both live masks at
  0x8003A1E4–A210. The coach also checks phase at 0x8007A974.
- Two isolated clients, injected shot and puck placement in the goal volume
  (goalie AI +0x10, 0x8007F98C). The native goalie counted the goal.
  Only the shooter reached state 0x5D for both a regular and a winning goal.
  In timed practice the shooter entered reward dialogue and both clients
  reached phase 4 with both masks and permanent bit 0 set during dialogue.
  In versus, with the first orb seeded, both clients reached phase 7 and
  both live masks and the guidebook showed 0x03. The owner later reported that the first invitation still repeated.
- Re-talk depends on coach AI +2 in addition to the phase and masks.
  StartDialog 0x80015D0C calls 0x8003A0D8, then 0x80015D14–D28 reads
  AI +2, copies it to +4 and selects the script at AI +0x10 + 4*index.
  The live table (AI +3 = 17) has practice at 0, reward at 7, versus
  invitation at 11 (accept selects 8), second reward at 12 and free
  practice at 14. Observed 11 and 14 after the native rewards.
  With the first orb seeded, a direct StartDialog probe reproduced index
  0 despite phase 4 and both masks. After the fix, seeding only slot 1
  gave index 11 and +4 = 11 on all three clients. This tests dialogue
  selection, not manual Triangle input or accepting the offer.
- Post-orb free practice, read-only comparison of two live Colossus clients.
  Both had orb bits 0x03, coach state 0, phase 7, prompt 14 and HUD mode 0.
  The skater was in state 7 carrying puck 214 in state 5 at different positions.
  Goalie 20 had AI +0x35 values 11 and 9 respectively, goalie 22 had 5 and 0.
  Practice therefore needs the full byte and must keep HUD mode 0.
  Two isolated clients with seeded orbs, a simulated remote shot and puck
  placement in the goal volume reached 12 from 11 on both, still in phase 7
  with HUD off. The free-play wire mode 3 is never written to native RAM.

- The coach (0x8007A7BC-A8D4) cancels the local match, phase 3 or 6 and HUD mode 0,
  when Spyro drops more than 256 below the floor: *(*(goalie AI +0xC)) + 0x164, or
  the goalie's own z without that link. Read 17540 on the live level. Above the floor
  it only takes the puck away. A death also cancels it. Accepting stores nothing in
  the checkpoint, only wins do (0x8004C214). **Seen**
- Match takeover, 2026-12-23: if the owner dies (game state 3), leaves the level or
  room, or drops off the ice, the lowest slot at the rink continues from the last
  snapshot with coach phase 2 or 5 and AI +0x6C = clock. `turn` in the message orders
  the takeovers. A goal whose sequence was cut has its latch set back to 1, so the new
  coach plays it without counting it again. With nobody at the rink the match ends. **Seen**
- Scripted runs with injected goals and deaths: host and guest as starter, a guest
  disconnect, a fall, a cut goal sequence, a win after the takeover (orb on both), a
  native CPU goal after it, a normal loss, three players. Not tested: a takeover
  with the puck in the starter's mouth, real play, visuals. **Seen**

## Colossus statues (level 13)

- Live read-only comparison after the reported missed burn: both games had
  mobys 73 and 74 in state 4, +0x49 = 1, but only 1 in the HUD and professor
  count. Professor 24 (type 0x193) links ghost controller 71 (0x23) at AI
  +0x38. Statues 25–29 and 72–76 (0x1E4) link 24 and 71 at AI +4 and +8.
- NTSC-U overlay 0x800772B0–73C8 checks hit bit 0x10000 and professor phase,
  marks +0x49 = 1, starts state 3 with timer 90, increments professor AI
  halfword +0x3C and sets +0x3E. State 4 is the burned pose (0x80077888).
  State 2 is green. HUD mode 3 at 0x80066F30 reads 0x80067088.
- 0x80075B1C starts the local introduction, professor states 20/21 and
  controller phase 0x80. Camera at 0x80075FD8, zaps at 0x800760E0/61DC.
  Phase 0x80 and ten burns tick AI +0x40 at 0x8007594C then queue +5 = 2,
  phase 0x82 and zap at 0x80075A48. Completion uses orb bit 4 (0x80075C58).
  The Yeti tests its room box via 0x8003873C at 0x80081E80, before state 1.
- Isolated two-client test with seeded active phase and native flame hit
  flags (.ignore/hk-2edcd1). Both reached 10, guest finished and entered
  dialogue at (112661,57327). Host stayed near spawn. Both received orb 4
  and cleared HUD mode 3. Natural flame targeting still needs a playtest.
- Yeti overlap test (.ignore/hk-6cd549). Guest entered the room 30 ticks
  after the remote claim, stayed in state 0 without bars, then left the
  trigger area. Host sent one terrain event, guest replayed one. Both
  recorded defeat and eight terrain entries at frame 39, one at frame 1.
  Actual rendering and simultaneous entry before delivery remain unverified.
- Isolated introduction (.ignore/hk-924f64), forced successful talk check
  near the professor. Host entered state 20 with ghost phase 0x80. Guest
  stayed near spawn with professor state 0, phase 1 and HUD mode 3.

### Glimmer: the mole that kept throwing rocks

- The rock's state 0 update (0x80077AE8) deletes it when Spyro is over 20000 away and it is not
  drawn (+0x4D = 0). The mod announced that as a bite, so the mole threw another one, and so on.
  **Seen** in isolated pairs. `balls_far` now keeps quiet beyond 16000 and brings the ball back
  on return.
- Mole AI +0x34 (0x80078E54): a dead rock, or one over 10000 from the mole, makes it throw again
  after about 31 ticks. 0 means it waits to be talked to. Each client's mole must point at the
  shared rock, or two moles replace each other's. **Seen** in isolated pairs.

- One rock at a time, as in the original (**Seen** in a solo run: none while carried, another one
  about a second after it bursts). While a partner has it, the other moles point at a hidden rock
  in state 0x70, which the native update ignores. It goes when the taker's next rock arrives, or
  when the taker leaves, or 150 ticks after the rock is used up.
- After a lizard the mole talks (3), then walks (2). An idle partner's snapshot with the same
  waypoint cancelled that walk. Only the client that leads a copied walk can close it now.
  **Seen** in isolated pairs up to the second stop.

### Hurricos storm balls in a mouth

Balls 0x34 (178, 179, 182 to 186, 191). State 1 is carried and 2 leaves the mouth. In both, the
position stays where the ball was taken and draw distance +0x4C is 0. The replica (state 10)
forced it to 40, so a partner saw and bumped into a ball that could not be taken. **Seen** in the
owner's live RAM. `HBall.mouth` now hides the replica and moves its body down. **Seen** in
isolated pairs with both roles, two bites in a row and the carrier leaving.

### Hurricos diode inventory and gates

NTSC-U level 21, overlay moby update at 0x8007BCC4–0x8007C7FC and paired
live RAM reads during the stuck third placement. Fixed type 0x38 indices
163, 164, 166, 167, 197, 210. AI +8 selects slot 0/1 (-1 before use).
Indexed words at +0x0C, +0x48 and +0x54 give terrain ID, socket actor
(type 185) and fence actor (91). Pairs 164/166 and 167/210 share sockets.
The latter pair opens IDs 2/3. Actor 197 opens ID 0.

0x80066F50 increments at 0x8007BDDC and decrements at 0x8007C54C.
AI +0x44 phases are idle, carried, placing, seating, seated (0–4).
Moby +0x49 nonzero dispatches by phase. Phase 3 sets socket +0x49,
starts the fence at +0x48 and plays terrain. Collision list 6 IDs 0–5
showed frame 1 for opened 0/2 and frame 0 for closed 1/3/4/5.
Both instances had 197/167 seated and 210 carried but HUD words 0 and 1.
Guest 210 had moby +0x49 = 2 with AI phase 1. The earlier crossing check
did not cover split pickup and placement. Offline replay verified mask
merge, HUD and collision restart flags. Live traversal and re-entry pending.

### Hurricos storm thieves (orb bit 2 in level index 4)

NTSC-U level_21 moby_update/func_level_21_8006F7A8.s, hud_update at
0x8006F620, paired RAM reads and isolated two-client simulation. The group
table at [0x800670E0] lists eight posts (180,188,189,190,192–195), ten
thieves (238,245,247,249–253,256,258), then eight balls (178,179,182–186,191).
254/255 share the thief type 47 but pass 178 in the intro (AI +0xC = 99).
NPC 42 links 223,255,254 at AI +0x34..3C. Controller 223 counts occupied
posts at +0x14 and dispatches via +4 (0x8007D524–598).

- 0x8007BA3C stores the post in ball AI +0x20 and the ball in post AI
  +0x10. The resting Z is post Z +130. Post +0x14 reserves a target.
  0x800779A8–9E4 skips empty, reserved and nearby targets. Thief AI +0x30
  holds the target and +0x2C the stolen ball. 0x800780CC–F0 detaches both
  links. 0x800772A0 handles damage, states 2/3 are dying. State 1 skips
  path selection while still accepting damage. HUD 0x80066FEC counts survivors.
- 0x80079EA4 queries group 1. Guard NPC +0x49 there, before 0x8007A224
  checks it, sets 0x80067148 bit 2, queues AI +5 = 2 and calls 0x8001F524
  at 0x8007A2F0. A nonzero survivor count with bit 2 set runs group cleanup.
  A test hung at 0x8004134C from 0x80079FAC on already unlinked actor 238.
  Native despawn with bucket -1 and preserving zero survivors fixed the replay.
- Verified with two isolated game processes. Injected falling balls (state 5),
  damage, stale reservations and falls below the level, leaving the game to
  seat balls, dispatch thieves, process deaths, zap and enter dialogue.
  Saw state 3 and tick rollback, simultaneous death with 10 kills and 3 posts
  retained, actor 258 entering state 15 and stealing in a separate run, and
  winner-only dialogue for both last kill and last placement. Spectator kept
  position and gained bit 2 while dialogue was open. A further checkpoint
  restored all eight reciprocal links and ten removals. Normal controller
  pickup/aim and visual presentation remain unverified.

### Hurricos guest flame collision

Actor 251 at (124596,73765,17536) had the same pose location and +8 hit
geometry on both live clients. Its +0x34 bucket was 303 on the host and
272 on the guest. State 1 skips movement and therefore spatial updates.
NTSC-U asm/updatemobys.s 0x800415DC–0x80041668 uses flag 2 on 0x80041538
to relink locally to (x >> 13) + 32 * (y >> 13). Flag 1 updates geometry.
Verified in two isolated instances with actor 251 at the observed position.
At guest (123346,72575,17765), yaw 31, the native flame missed in bucket
272. After relinking to 303, the same shot set +0x18 to 0x10000 and entered
state 3. Both peers reached 0xFD and nine remaining. The test injected
Circle into the first pad sample (0x800683B4, 0x8002FC78–FD98), not damage.

### Hurricos entrance contacts and tower

Live guest RAM showed charge damage 0x20000 on hidden 249 and 250 at
(119665,60416). NTSC-U 0x800772A0 consumes damage before route selection.
Moby +0x4C starts at 32 offscreen, becomes 0 at 0x8007783C and reaches
40 on dispatch at 0x80077A20. A two-client test reproduced two false
kills when the first ball and hidden contact coincided with pose replay.
Filtering before both replay and overlay update retained ten survivors.

Actor 257 runs 0x800736A4. After the group query at 0x80073734 it calls
the camera at 0x8007377C and runs timers 90, 30 and 120 before signaling
NPC 42 +0x49 at 0x80073898. Live host had phase 3 and camera 9 stuck.
Verified via isolated client logs with guest first and last placement
and host contributions. Guest ran phases 2/0, 2/1, 2/2 then zap and
dialogue. Host stayed in camera 0. Both ended in 3/3 with bit 2,
camera 0 and letterbox off. Tests used injected contacts and placements.

### Hurricos delayed electric fences

NTSC-U level 21 and paired live reads. Type 44 robots 134 and 153 link
to type 91 fences 225 and 276 via AI +0x28. Damage (0x8007674C) and route
progress (0x80076B40) clear fence AI +0x18. Only the latter consumes the
link (-1). At 0x8007D13C a closed fence waits on this flag before creating
four local type 67 beams at AI +0..0xC. Diode 197 starts shutdown at
0x8007C730. In both live games 134 was gone with link -1. Only the guest
still had hold 1 and four null pointers on 225. In isolated games, host
damage to 153 reproduced this mismatch on 276. Retest with simulated link
consumption on 134 and host damage to 153 showed four beams on both peers
for each fence. Guest phase 3 placement followed by approaching 225 yielded
phase 4 and fence state 0xFD on both. No visual or crossing check.

### Hurricos fan switches and challenge HUD

NTSC-U overlay 21 and paired RAM reads. Type 123 buttons 170/171/172
use bits 0/1/2 of 0x800671C0. AI +0x0C links type 77 fans 161/165/273.
AI +0x10 links covers 135/139/136. Damage sets +0x49 at 0x800732E0.
That branch locks Spyro and calls the camera at 0x8007337C. The saved
bit path at 0x800732E4 instead advances the fan at 0x800734B0 without
camera control. Fan AI +0x18 slows from 128 to +0x1C (11/7/4) at
0x8007CD74. Remote button updates need range 255 until phase 2.
Isolated paired runs injected button hits after cover removal. Alternating
guest, host, guest gave camera 9 only on the hitter, both cameras returned
to 0, and all three speeds converged even after guest checkpoint reload.

HUD 0x8006F620 branches on 0x80066F30 before drawing 10 minus 0x80066FEC.
0x8007A1CC tests the exit volume before clearing the context. Live owner
guest had context 1 and zero survivors with the orb, host had context 0.
Injected the same completed HUD state on guest and observed context 0
through all three camera sequences and respawn. No visual verification.

### Hurricos intro release outside the HUD area

Live host 13644 had 254/255 both 0xFD and ball 178 idle. Guest 12960
had states 7/8 and ball state 3. Both HUD contexts were zero with ten
survivors. NTSC-U 0x80077550 checks the partner before leaving the pass
loop. In paired simulation host damage to 254 left ball 178 idle by tick
791 while 255 escaped only after tick 821. Publishing the initial resting
pose put both clients at (120805,54068,16454) with both actors gone.
Guest checkpoint reload retained that pose and guest placement registered
post 1 on both clients. Neither intro actor counted as a challenge kill.

## Ocean Speedway (level 25)

Source: NTSC-U level_25/moby_update and speedway assembly, isolated RAM
and paired runs. The 68 fixed actors include race rings 0–7 (142),
arches 8–15 (143), controller 16 (402), targets 17–24 (164) and
25–32 (144), and 20 challenge rings 47–66 (142). Types in hex.
Ring AI +0 is 1 for race and 0 for challenge. The unused set is
removed during setup, so despawn alone does not establish a hit.

- 0x8006ABF8 byte selects the challenge, +1 signals failure. Ring state
  3 at 0x80078080 calls the race scorer or increments 0x80066FEC
  (challenge). The controller compares with 20 at 0x800764F0.
- 0x80066F1C points to Ocean scorer 0x800726EC. The four type IDs and
  time bonuses are at 0x80061920 and +0x20, stride 0x58 per speedway
  indexed by 0x80069894. Scores at 0x80069898 are four words in order
  142,143,144,164. Last category at 0x800698A8, clock at 0x800698AC.
  The scorer skips bonuses after full completion. The native controller
  enters phase 3 at 8/8 in all four, then handles results and awards.
- Arch state 1 at 0x8007859C and damage mask 0x30000 at 0x8007870C
  and 0x80078E64 enter the other scoring branches. 0x80040E94 skips
  distant actors unless signed +0x4A is negative or +0x4D is set.
  Paired injection verified distant hits, bonuses, four scores of 8 and
  phase 3 on both clients. Forced challenge mode and ring states verified
  separation and late catch-up. The owner completed both the Ocean race
  and orb challenge in game without issues.
- The challenge rings were shared until 2026-12-26. They are personal now,
  as in the other courses. Paired runs with forced entry and ring states:
  3 and 1 rings stayed separate (the previous build merged them into 4),
  each player failed alone, one player's win left the partner's ride
  running, both won at once with one orb each, and race hits still synced.

## Metro, Icy and Canyon Speedway races (35, 45, 55)

Sources: NTSC-U level_35/45/55 moby_update and speedway overlays and
isolated fixed-array dumps. Types in hex. Each has four groups of eight
in native score order, with stable IDs given by fixed index within group.
As in Ocean, the clock skips updates when byte 0x8006ABF8 is nonzero
(0x8007907C, 0x800794DC, 0x80079AF8 respectively). Keep the challenge
actors local until their own scripts have been traced.

| Level | Fixed count, timer index, scorer | Actors and native scoring branches |
|---|---|---|
| Metro | 50, 7, 0x8007278C | Fixed 206 and 64 point through AI +0 to spawned 207 and 63, scored at 0x800786B8 and 0x80077948. The children enter states 1 and 4. Type 3A enters state 2 after scoring at 0x80076EE8. Arch 208 scores in state 1 at 0x8007898C. |
| Icy | 86, 7, 0x80072A74 | 265 despawns after 0x80077510. Arch 28D scores in state 1 at 0x80078CD4. Types 25E and 25F leave state 0 on hit at 0x80076FD0 and 0x800772A8. |
| Canyon | 61, 0, 0x80073034 | 263 and 264 leave state 0 at 0x800769EC and 0x80076C44. Ring 2C8 scores in state 2 at 0x800796AC. Type 261 enters state 5 after 0x80076514. |

Paired isolated tests on all four courses injected overlapping hit states
and damage flags, then let the guest trigger the remaining targets. Both
clients reached mask FFFFFFFF and four native counts of 8. This exercises
scoring and replay. Physical attacks, rewards, retries and the three
additional orb challenges still need gameplay verification.

### Shared race clock and team elimination

Ocean controller 402 loads the initial clock from 0x80061968 + 0x58
times the speedway index at 0x80079888. Phase 1 subtracts the frame
step at 0x80067018 from 0x800698AC and adds it to 0x800698B0 (elapsed
in 60ths, capped at 35999). Phase 2 mirrors elapsed into the clock on
replays. Phase 3 stops the clock. A group bonus is at 0x80061940 +
0x58 times the index + 4 times the native category.

Ocean action 0x2C, substate 1, calls [0x80066F8C] at 0x8006F83C after
the action timer reaches 61 or input skips the wait. The timer uses the
same results path on expiry. State 2 runs 0x80070994. In the initial
results page, once 0x800698F0 reaches 7 (0x80070AB4), pressed bits 0xA000 toggle row 0x800698F4 before 0x840
confirms retry (row 0) or exit (1). The award routine [0x80066F80]
reads 0x80069898..A4, even for an eliminated player.

Paired isolated tests injected an eight-second offset, hits and action
0x2C/1 with timer 65. All four courses converged and continued to update
scores on the eliminated client. An early retry was blocked,
both clocks showed 1836 at elimination and the new run began with no
hits. In another run the guest finished alone and both received 400 gems
after native results confirmation. Replay clocks caught up. Visual
placement, pauses and disconnects remain unverified.

### Metro Speedway orb challenge (level 35), audit 2026-12-22

Sources: NTSC-U level_35/moby_update assembly, RAM dump and isolated runs
in .ignore/metro. Types in hex. The challenge stays individual by owner
decision: loot reaches the water before a partner could get there.

- Actor 27 (205, Mayor) gives the challenge. AI +2 selects the dialogue:
  0 busy, 1 offer, 4 failure, 5 repeat win, 6 first win. AI +4 is the
  answer (2 accepts). The offer needs the all-in-one race word at
  0x80061960 + 0x58 (0x80078254).
- 0x8006ABF8 = challenge running, ABF9 = failed, ABFA = won. Each change is
  also stored in the checkpoint and followed by a personal reload.
- Actor 46 (51) is the thief. It follows a 300 point path from AI +0, at a
  speed that depends on the local Spyro (0x80077424 to 0x80077544).
- Actors 34 to 45 (37) are the 12 fixed targets. +0x49 is 1 when aimed at,
  2 when hit and 3 once its loot is out. The spawn at 0x80076CE4 creates a
  dynamic 237 (loot). The thief's shot is a dynamic 24E.
- Loot 237: state 3 collects it and adds 1 to 0x80066FEC (0x80078DAC).
  State 4 hits the ground and sets ABF9 (0x80078DD4). At 12 the Mayor
  sets AI +2 to 6 or 5 and reloads (0x80077E60). Spyro action 0x2C also
  fails the attempt.
- 0x80061970 + 0x58 is 200 until the first win is confirmed, then 0. It
  picks dialogue 6 (sets bit 0 of 0x80067148, orb 0x80069FDE) or 5.
  Ocean, Icy and Canyon use it the same way (stride 0x58). merge_orbs
  clears it when the orb comes from a peer, so a repeat picks 5.
- Verified with injected race wins and positions, native talk, thief, loot,
  award and results: solo, both at once, guest or host finishing, one
  failing. Attempts stay separate. The total stays at 1 after a repeat.
  The orb is sent during the award dialogue and the results menu. Before
  that, the peer waited until the winner left the menu. A guest without the race win received
  its 400 gems. Its access to the offer follows from the code, not tested.

### Icy Speedway orb challenge (level 45, index 19), audit 2026-12-26

Source: NTSC-U level_45/moby_update and paired isolated runs. Types in hex.

- Actor 84 (28A) is the ice block. Breaking it frees Hunter, actor 16
  (28B), state 3 to 0. Fixed actors 18 to 67 (290) are the 50 targets,
  20 active at a time. AI +0x10 is the path node where each one expires.
- Accepting sets 0x8006ABF8 at 0x80078278. Hunter follows a path of 102
  nodes and tows the local Spyro (action 0x3C) through actor 28C, stored
  in g_Spyro +0x218. Target state 2 adds one to 0x80066FEC at 0x80079134.
  The controller needs 50 at 0x800786F0. One missed target sets
  0x8006ABF9 at 0x80079114.
- The race sampler is off while 0x8006ABF8 is set, so targets, count and
  failure stay local. Injected target state 2, native tow, expiry and
  award: guest alone, both at once, a failure at 5 followed by a retry to
  50, and a partner hitting race targets meanwhile. Every finisher got
  dialogue 6 and one orb, total 1.
- During the ride a dynamic 28C in state 0 is the glider over Spyro. Actor
  16 is the vehicle, and three 29B at its position are Hunter (states 0 to 3,
  animated) and two wakes (4 and 5). The mod draws all of them for the
  partner: glider in the item field, actor 16 in the Sparx field with the
  animation words of 29B in its first eight bytes. A second 28C (state 1,
  behind Hunter) is not sent. No rope shows in the rider's own view either.
- Not tested: real steering, a player leaving mid-ride, repeat after the
  orb, three players.

### Canyon Speedway orb challenge (level 55, index 24), audit 2026-12-26

Sources: NTSC-U level_55/moby_update and moby_spawn assembly and isolated
host and guest runs in .ignore/canyon. Types in hex. Rail shooter: Spyro
rides a flyer along a fixed path and must shoot 25 targets.

- Actor 33 (2C5) gives the challenge. AI +2 is the dialogue: 1 offer, 2
  accepted, 4 failure, 5 repeat win, 6 first win, 7 retry accepted. AI +4 is
  the answer (2 or 7 starts). The offer needs the all-in-one race word.
- 0x8006ABF8 = running, ABF9 = failed, ABFA = won. All are stored in the
  checkpoint and followed by a personal reload, as in Metro.
- Actor 34 (2C6) is the flyer. AI +0 is the path (node count at +0, current
  node at +2). AI +0x18 and +0x1C are the aim, +0x38 the locked target. It
  writes the local Spyro and camera every tick, so it must stay local.
  Circle spawns a dynamic 2CA, which homes on the lock (0x80078BE4).
- Actors 35 to 59 (2C7) are the targets. AI +0 is the flyer's index, +4 the
  node where it appears, +8 its last node, +0xC how it moves. They stay
  hidden while ABF8 is 0. A hit enters state 2 and adds 1 to 0x80066FEC
  (0x800793CC). A single target left behind sets ABF9 (0x80078EC4).
- 25 hits set ABFA (0x800781D8) and start dialogue 6 or 5 (0x80061970 +
  0x108), as in the other speedways.
- **Seen**: solo, guest alone, host alone, both at once, a second win after
  the partner's, failure with 5 hits and restart from 0, and a partner racing.
  Attempts stay separate. Each client ends with orb 1 and total 1. The orb
  reaches the partner during the award dialogue. A later win shows dialogue 5.
  Race hits did not reach the challenge.
- During the ride 0x8006A250 is set, so the partner gets visible = 2 and
  hides his model. The 2C6 model includes Spyro, so the mod sends it in the
  item field and the partner sees the flyer with its rider (screenshots).
  Shots and targets stay private. The partner's own actor 34 stays idle.
- Injected: the race win, the position beside the NPC and the lock on each
  target. Talk, shots, hits, failure, award and results ran natively. Not
  tested: manual aiming, the guest leaving mid-ride, re-entry, three players.

### Speedway victory before confirmation

Ocean NTSC-U 0x80070790 checks four category words at 0x80061950 and
the all-in-one word at 0x80061960 (stride 0x58). Each new award adds
the value at 0x8006196C (80 gems). The results renderer 0x800712B0
reads the flags before confirmation. Winners advertise 32/32 in progress
byte 1 and leave their own flags untouched until native confirmation.

Three isolated Ocean clients verified the transition with team elimination
enabled. Injected hits on the guest ran through native scoring. While both
winners stayed in state 2, the newcomer had phase 2, empty targets and
400 gems. Injected confirmation on the host joined that replay with
matching targets and 400 gems total. Other courses still need this test.

### Retry highlight

Ocean NTSC-U 0x80071EE4 selects Retry via [0x80061B10 + 4 * language]
(language at 0x80067118). It calls 0x8004D984 with text, x, y and a
palette index alternating between 0 and 1 from frame counter bit 3.
Exit uses x=336 instead of 176. NTSC-U RAM disassembly at 0x8004A374
shows the palette at 0x800637D4. Index 13 emits 0x64808080 (grey).
With two isolated clients and injected falls, 46 waiting draws emitted
0x64808080 and 48 emitted 0x64B8B8B8 at (176,202). The caption shade
matched each packet. Exit retained gold. Both native gold values returned
after the last fall. Visual blink contrast still needs playtesting.

### Crush's Dungeon (26) — cleanup hang, 2026-12-21

NTSC-U owner dump (06:03:19, openpete.log.2, hang-ram.bin). Fixed actor 0 (type 143, AI 0x8010DBCC) owns six dynamic type 0x219 children. Level code 0x800723E0 checks AI +0x48, then 0x8007241C stores each spawn result at +0x48 through +0x5C. Cleanup checks the first slot and calls Despawn for all six at 0x80073464, clearing each on return. At the watchdog trip RA=0x8007346C, A0=0x801042A8 (slot 51, AI +0x4C), all 88 bytes zero. First link already cleared. Despawn loops at 0x8004134C looking for this absent actor in bucket 0. Confirmed in dump. Generic world replication copies these offsets within the 256-byte AI prefix. Remote overwrite is a likely source, not traced. Preserve local references and pair spawn/cleanup locally. Do not identify these children as fireballs without a separate trace.

Crush combat (level_26, overlay 13). AI +0x28 is HP, +0x29 hits left in phase, +0x2A phase, +0x2E introduction started. Native contact at 0x800720F8 checks moby +0x18 bit 16 and rejects hits while AI +0x48 is occupied. State 6 precedes the falling rocks. 0x80072D10 decrements HP, and zero enters state 20 with timer 420. 0x80073030 sets 0x800646A6 and the level flag at 0x8006B264 + index, then calls 0x80019230(7). Observed both clients reach state 20 and load Autumn Plains (30) after guest flame inputs and assisted positioning. The direct level start bypassed the entrance.

Fireball type 0x90 uses 0x800773A8, caller 0x800734C8. Spawn at 0x800776BC reads local position and velocity (+0xA0), writes signed XY velocity to projectile AI +0/+2, spin to +9, trail pointer to +0xC and boss to +0x14. AI +0xC4 of the boss selects a local rotating trail buffer. Native movement at 0x80073708 adds the two signed components. Paired shot trace observed the same start (37330,21738,11040) and next sampled position (35533,21738,11040) on both clients. Sources are the owner dump and isolated 2026-12-21 tests.

Crush AI fields about the local Spyro: +0x34 (s16) starts at 0x50 when Spyro is in action 0x1A (knocked
down) and Crush is not in state 4 or 5. While it runs, 0x800721A8 ORs 0x16 into g_Spyro+0x24, which hurts
the local Spyro. +0x44 counts how long Spyro has been in mode 4. Streaming +0x34 made one player's rock hit
hurt everyone. It showed in the chase (phase 2, state 9, then the swing in state 4) because the player hit is
usually the closest, whose copy of Crush is sent. Both fields are local since 2026-12-26. **Seen** before and
after, both roles, partner 16000 units away. State 9 was forced, the swing and the rocks were native.

Death recovery in isolated host and guest runs (2026-12-21). With the target 4000 units south of Crush and the observer 8500 units west, the fireball moved south on both clients. The guest died with zero Sparx health, entered game state 3, then returned to gameplay at level tick 18 with the initial seven HP. At tick 21 Crush had the surviving five HP and matching movement. Reversed roles on the build with shield cleanup: host state 3, native reset at tick 18, restored five HP by tick 24. Tests injected player positioning, health and virtual pad input. No boss HP, damage flags, projectile, victory state or exit was injected.

### Gulp's Overlook (level 46, index 20): audit, 2026-12-23

Sources: NTSC-U level_46/moby_update assembly and isolated host and guest runs.
`levels/gulp.c` now runs the fight. The failures below were seen before it.

- Seven fixed mobys. 0 is Gulp (0x191, update 0x800716AC, inferred AI length
  0x58). 1, 2 and 4 are the pterodactyls (0x199, 0x80076EF8). 3 is type 0x1A4.
- Gulp AI: +0 no-hit flag, +4 set up, +5 phase, +6 hits left in phase, +0x34
  local model 0x1B2, +0x38 the item he is after, +0x48 its type, +0x4A HP (10),
  +0x50 fight started. State 2 is a hit, 15 eats an item, 16 is the death.
- Damage is any of 0x10100000 in moby +0x18, read at 0x80071B6C.
- Pterodactyls drop 0x19E, which opens into 0x196, 0x197, 0x198 or 0x1BF. Each
  client spawns its own. A charge (0x20000) on 0x196 or 0x197 launches it along
  Spyro's yaw. Eating a 0x1BF gives Gulp one HP (0x80072AC0).
- The death sets the flag 0x8006B278, 0x800646AA = 1 and calls 0x80019230(11).
  0x800648F4 is zero for Crush, Gulp, Ripto and both levels after him, so none
  of them counts as a talisman.

Failures of the generic stream (**Seen**, fixed):

- Freeze. The stream copies +0x38, a pointer to an item that only exists on the
  sender. At the end of state 15 Gulp despawns it (0x80072A74). With another
  type or an empty slot there, Despawn loops at 0x8004134C with
  RA = 0x80072A7C. Traced that way on a host at HP 5 (slot 10 was 0x19E there
  and 0x197 on the guest). A guest who joined at HP 6 also hung with an empty
  target slot in state 15; its return address was not checked.
- Lost hits. With the partner closer to Gulp, a hit lowers HP on the attacker
  and the partner's snapshot restores it (10, 9, 10...). Same with the roles
  swapped. HP ended at 10 on both.
- Reset. A client that loads the level starts with a fresh Gulp. If the other
  player is farther from him than the entrance, the fresh copy wins: HP 8 to 10
  for everyone, after a late join and after a partner's death.
- Items differ. The same drop was 0x196 on one client and 0x197 on the other,
  and a launched item is not drawn for the partner.
- A player who is dead when Gulp falls reloads into a new fight with HP 10
  while the partner goes to the ending.

Working (**Seen**): start of the fight, position and phases, hits when the
attacker is closest, deaths with the survivor nearby (both roles), and the
ending for two living players (level 77, flag and 0x800646AA on both).

The module (**Seen** in isolated runs, no freeze in any of them):

- One client leads Gulp, the pterodactyls and their drops. The lead has a term,
  follows the nearest player and changes hands after 45 silent ticks. A client
  that has just loaded listens first, so it adopts the fight in progress.
- Items carry an id. Only the leader's drops and hatches are real: the spawn
  function (0x8007A9A0, overlay 25) returns 0 elsewhere, which the native code
  handles. +0x38 travels as an id. +0, +0x2A and +0x34 stay local.
- AI +0x2A counts down from 80 after Gulp runs over the local Spyro (animation
  0x1A in g_Spyro+0x50). While it runs, 0x80074584 ORs 0x16 into g_Spyro+0x24,
  which flattens him and costs one health. Streaming it flattened every player
  (**Seen** at 11320 units with the timer injected on the leader). Kept local,
  only the player who was run over is hurt, with either role as the victim.
- The launcher leads its item, and only its client counts the hit. Taking a hit
  also takes the lead.
- Despawn (0x8004132C) ignores an actor that is already gone in this level.
- The winner repeats the result for 20 s from the ending. A client that was dead
  takes a last native hit and follows to level 77.
- 0x198 is the bomb Spyro carries: state 1 in the mouth, 2 thrown from the local
  Spyro, 3 in flight, 4 and 5 exploding. A partner sees state 0x70, which its
  update ignores. States 1 and 2 must never be streamed.
- A superflame shot takes no HP from Gulp, before or after shots stopped hurting as copies (**Seen**).
- 0x1BF is food for Gulp, not a weapon. Its damage mask is 0x970000, which he
  ignores. A solo run confirmed that hitting it slides it and lowers no HP.

Checked: hits with the partner closer, carried bombs thrown by the guest (HP 9
to 5 on both), eating at low HP, guest death with a distant survivor, late join
at HP 5, death of the leader, both dead (fresh fight), victory with either
player dead, the leader disconnecting and three players.

Injected: positions, falls, many of the hits, the charge on the items, the type
of some drops and the bomb's pick-up and throw states. Not tested: Elora's
entrance, high latency, picking the same bomb at once and all visuals.

## Crystal Glacier (level 32, guidebook index 11)

NTSC-U, 2026-12-21. Isolated two-client probes in .ignore/ice, native level
overlay from host.bin. Tick labels T are per-client probe samples, not a
shared clock. The initial scan has 233 fixed actors. The guidebook tables
give 4 hundreds and 2 orbs. 105 gem keys total 400.
Use +0x3B and +0x50 to identify them. The 69 loose gems total 180. Both
clients retained the same bits after the checkpoint reload in split.

- Type 0x61 groups are 0/11/12 (catapult), 6/15/18/19 (steps) and
  25/27/30 (prison). In route the remote steps stalled in states
  32/33/30/30 while the initiator had 34 on all four. In swap, approaching
  the group on the other client let them converge. Check proximity before
  diagnosing a permanent block. In bridge, guest flame and native dialogue
  with 66 set 0x8006B26F on both. Host stayed at spawn in gameplay.
- Moneybags 43 (0xAE), AI +1 low seven bits select price entry 0 before
  the affordability check at 0x8007DD4C–0x8007DDA8 replaces the byte with
  0xFF. +0x34 is the saved payment index, +0x28 the track ID at load
  (0x8007DDAC–0x8007DDFC). Both pay and bridge used 400 assisted wallet
  gems, then native purchase. Both wallets dropped to 200. In bridge all
  five list 2, five list 4 and one list 6 tracks for ID 0 stopped at frame
  107 on both clients. A probe at (51000,27600) fell to Z 5943 on both.
  This does not verify walkable bridge bounds.
- Shaman actors 64/65/66 (0xC6), George 34 (0x5E), fish 44–46 (0x5A).
  At 0x80079A3C–0x80079ACC George checks path index AI +0x10 below 4,
  distance below 7000 and height difference below 1400 relative to
  moby Z minus signed halfword +0x38, then checks 0x8006A0B0 before
  state 8. Following at constant Z 10300 missed the second approach at
  (58280,86790,12481). Following at the adjusted height advanced it.
- Draclets 47–63 and 67 (0x50). Hit path 0x800787C0–0x800788F8 sets
  state 3, releases the AI +0x48 reservation and cleans the +0x2C child.
  At 0x80078C88–0x80078D40 a neighbour in 50 can be reserved as 51,
  storing its pointer at AI +0x48 and timer at +0x3C. Count neither
  state as permanent removal. Gate 23 (0x1D0) has AI +0x64 = 15.
- Native fish update 0x80079710–0x80079738 suppresses a jump near Spyro
  unless moby +0x49 is set. George sets this byte on the fish indexed by
  AI +0x20 + 4 * path at 0x80079E40–0x80079E80. In george both reached
  path 2 at fish 46, then guest death at T3151 reset only its George.
  Host ended at (27040,95868,10240), path 2, guest at
  (39045,99574,10289), path 0. No second approach after that reset.
- Draclet tests assisted the spirit requirement with 15 at 0x80066FB0
  and used positions, health and virtual flame. No hits or rewards written.
  In solo the host was at spawn from T600, guest alone attacked. Host
  T1441 (88646,94547,9696), camera 0, became (42866,22086,5944),
  camera 11 by T1471 without a position write. NPC 64 automatic dialogue
  was refused on host at mod frame 1865 (last remote 1858), accepted on
  guest at 1866 (last remote 993). Guest orb mask 1 at T1456, gameplay
  at T1771, host mask 1 at T1831. The dialogue filter in
  spyro_mp_world_refuse_dialog cannot prevent the preceding relocation.
  In alone guest died at T1636. Host ended with all 18 in state 50,
  guest with only 62 and 67 in 50 and the rest in 0 after reload.
  In cave both attacked and both were moved to (42870,22077,5943).
  All 18 reached 0xFD, no sampled dialogue or orb on either side by
  T3781. The cause of the missed award was not logged in that run.
- In finish the host died during the joint attempt and reloaded. Both
  reached all 18 at 0xFD. Host NPC 64 automatic request at frame 2099
  was refused (last applied 1892), manual at 2116 accepted. Guest manual
  at 2140 also accepted. Both had mask 1 and one total orb by T1936/1921.
  This establishes a manual recovery in this run, not a universal fix.

### Crystal Glacier multiplayer fixes

#### Starting catapult

NTSC-U overlay and two-client traces in .ignore/bone. Builders 0/11/12
(top/base/middle) use AI +0x80 for their local ice child. Flame bit
0x10000 at moby +0x18 releases it at 0x8007ACD0. AI +0x46 gates the
rescue dialogue check at 0x8007AF74. The word pointed to by AI +0x7C
is a script phase, not a count of thawed actors. State 3 leaves for 22
at phase >= 3. In 23, +0x49 marks each stacked actor. The top's AI
+0x44 phase 3 checks local position against AI +0x48 and
abs(Z - 10280) < 300 at 0x8007BA5C. Phase 4 locks the player, then
starts bone 33 (0x99) at 0x8007BDD4. Phase 5 disperses all three to 24.
The bone starts terrain 5 and counts down AI +4 before writing
0x10000010 to 0x8006A1FC at 0x8007D73C. In before the guest at
(98263,93030,10280) launched the host at X 100863 too. In retry,
rearming during countdown triggered a second lock before takeoff.

In .ignore/bone2/verify, positioned players and virtual pad flames
exercised native rescue, bone contact and flight. The observer at X
100863 stayed near Y 93030 in both role orders. Riders reached Y 64392
(guest) and 64377 (host). After guest death at T1460 and checkpoint
reload, all three were stacked by T1600. A new launch at T1800 reached
Y 64364 without another flame. The two clocks differed by 237 samples.
In .ignore/bone2/both the host assembled the crew before guest startup.
Guest had all three ready at T22 with zero dialogue samples. Guest alone
crossed at T199. A shared test signal then positioned both on the bone.
Both crossed (host Y 64392, guest Y 64394) and all three rearmed on each.

#### Spear platforms and ice shells

Stalled rescue, live read-only captures .ignore/spear (2026-12-21).
Both players in gameplay, 6/15/18/19 all in state 3 with no shell
links, enemies 13/14/16/17 in 0xFD. All four AI +0x7C point to
0x801917B0, stuck at 1 on both clients. This is AI +0x8C of builder 6,
inside its 256-byte snapshot. Overlay 0x8007B2D8 skips invitation if
nonzero, 0x8007B50C increments the phase on dialogue return, and
0x8007B464 requires exactly 2 to begin state 30. No actor in 20/21
remained to advance it. The capture cannot identify which write
stranded the phase.

The receiver keeps AI +0x8C local for 6 and protects local speakers
in 20/21. In .ignore/spear/replay.c both captured copies recovered
phase 2, while replacing any crew member with 0/1/2/7/20/21/0xFD
kept phase 1. In native the guest used virtual flame and held dialogue
from T606 until T806 while the host remained in gameplay at spawn.
Both built all four 0xA2 steps and jumped from step 6 (+385 Z).
In recover, forcing the four idle states and phase 1 through T540 with
the players at the captured positions led to native state 30 on all
four at T541 on each client.

NTSC-U, 2026-12-21. Read-only snapshots of two live clients on step 6
in .ignore/steps. Both had builder 6 (0x61) at (97324,46246,12449),
state 34. Its spawned 0xA2 at (97124,46231) had Z 13049 on the grounded
client (Spyro Z 13382, action 19, mode 0), but Z 12288 on the falling
client (Spyro Z 13221, action 6, mode 3, 15542 ticks). Steps 15 and 18
also had Z 12288 on the latter. State 33 at 0x8007C3B0 creates 0xA2
at builder Z + 600 before setting 34. Reload state 39 returns through
0x8007C598 to 33. Match child +0x3A to builder 6, 15, 18 or 19.

0x8007AB4C spawns shell 0x4B and stores a local pointer at AI +0x80.
State 7 (0x8007B178) can refreeze a builder. Do not remove shells in
states 0 or 7. A native thaw switches the shell to animation 1, then
clears the pointer. The falling client retained intact shells for 18,
25, 27 and 30 with all four pointers zero. The other retained one for 27.
In .ignore/steps/fix with host flames and injected positions, both
clients landed near (97207,46358) and gained 385 Z after virtual Cross.
In swap the guest used flame. At T1381 neither client retained ice
for the four wall builders or three thawed prison builders. Guest death
at T1420 reloaded all four steps by T1751. Forcing guest step 6 Z to
12288 at T1900 recovered 13050 by T1901. Positioned above each step,
both players landed in mode 0 and jumped in action 5, mode 2. These
are separate landing probes, not a continuous climb or rendering test.

Refreeze regression, 2026-12-21. Live snapshots in .ignore/frost had
builder 6 frozen in state 0 at (106885,47063,11636) on both clients.
Host AI +0x80 still held 0x8018EF04 (slot 240), now a 0xFB with parent
57. Guest held 0x8018F534 (slot 258), a live 0x4B with parent 6.
Host builders 15 and 19 also retained links to freed slots while thawed.
Both 0x8007AB4C and 0x8007B178 skip creation on a nonzero link.
Initial shells fall within the setup array, so index-based despawn
replication can bypass local unlinking. Match live shell type, parent
and animation. Animation 2 forms the ice and 1 breaks it.

In .ignore/frost/cycle, native flame and enemy 13 refreeze with
alternating players and a distant observer gave one linked shell in all
1994 sampled gameplay frames with builder 6 in state 0. In replay,
injecting a missing shell and a link to a live 0xFB at T86 produced a
valid local shell by T87. The projectile retained parent 47. After
another guest flame and native refreeze, host slot 253 and guest slot
254 each held a shell for 6. Offline replay.c also checked both saved
RAM images, preserving the unrelated projectile and valid guest shell.

#### Orb challenges and staircase

Snowball rescue, NTSC-U overlay trace. Builders 25/27/30 have subtype 5
and AI +0x78 = 6. At 0x8007AE74 the automatic thaw path requires no
active members of group 6 (24/26/28/29/42 in the level dump, counted
by 0x80039218). With three thawed, 0x8007B000 sets +0x49, then
0x8007B07C enters state 20 and 0x8007B4AC calls StartDialog directly.
No second approach check on this path. Idle state 3 separately checks
talk eligibility at 0x8007B3AC.

Two-client .ignore/snow/last, positioned host and virtual flame.
Builders 25/27/30 all idle at T619 with 42 still active. At T748
all five enemies had despawned. Phase stayed 0 through T1018.
Positioning within 941 units of 25 at T1020 opened dialogue by T1030
(manual=0, refused=0). Both clients reached state 45 and removed
snowball 8. The live captures were already in state 45 and cannot
establish the player's order of kills and thaws.
In .ignore/snow/auto the guest killed all five by T388 and flamed
the three builders. After the last hit, positioning at (43223,56900)
put the guest over 13000 units from 30. Its +0x49 was 1 at T850 and
the guest entered dialogue by T931 (manual=0, refused=0).

#### Multiplayer rescue dialogue

The NTSC-U branch at 0x8007AF74 checks AI +0x46 once per builder.
On the first thaw update, 0x8007AE44 counts group members outside
states 0 and 7 if the enemy group has no live members. The group IDs
are moby +0x43 and AI +0x78 respectively. Subtype 1 (0/11/12) has
no enemy prerequisite and requests dialogue at counts 1 and 3.
Subtype 4 (6/15/18/19) checks enemies 13/14/16/17 and count 4.
Subtype 5 (25/27/30) checks group 6 and count 3. Moby +0x49 in
state 1 locks the player at 0x8007B028 before StartDialog. Clear that
bit on replicas and mark the automatic check consumed. Leave fallback
eligibility at 0x8007B3AC to native code. States 20/21 and the phase
at AI +0x8C of 6 and 25 remain local. The V message rescue byte uses
bits 0-2 for pending talks (90-frame expiry) and 3-5 for assembly.

Isolated .ignore/rescue/auto used virtual flames and positioned players.
Guest, host, guest thawed the initial crew. Only guest saw talks 0 and
12. Host alone saw 19 after defeating the four enemies. Guest alone
saw 30 after defeating five, including when moved away during thaw.
Both clients reached three stacked builders, four state-34 steps,
three state-45 snowball builders and removed actor 8. In late, leaving
42 until after thaw required approach to 25. Enemy 17 refroze two
step builders in that run and neither client advanced prematurely.
In split the guest thawed 6 while 13 was still active and then killed
13. All four waited in state 3 until the host approached 15 at T1050.
Only the host entered dialogue (manual=0). Both reached four state-34
builders. No fallback damage injections fired in auto, late or split.

- Tik scans group 7 at 0x8007E114. States 50 and 51 are down and 3
  delays completion until the fall ends. A neighbour launches the return
  (53) at 0x80079260. Native landing restores AI +0x4C to moby +8 and
  AI +0x0C to position at 0x80079434. Tik clears his AI +0x38, marks
  and removes the group, sets 0x80067148 bit 0 and queues AI +5 = 2,
  then calls 0x8001F524 at 0x8007E35C before checking for talk. Keep
  the NPC local and filter the zap at return address 0x8007E364.
- In cavefinal the guest reached dialogue and orb mask 1 by T1366. Host
  got the mask at T2161 without leaving (88646,94547,9696), camera 0.
  A later manual approach left one total orb each. This run held the
  shared spirit count at 15 through local T1900, so its kill totals are
  not comparable across asynchronous starts. In death2 the guest died
  at T1051 and both had indices 56–63 and 67 down by T1306/1276.
- In stairs all four builders reached 34 on both clients at matching
  positions by T1246/1231 after both left the area. Guest earned the
  talisman while the host remained at the entrance. The transition uses
  a temporary negative +0x4A until native movement ends.
- George's AI +0x18 is a sound handle (0x8007A5B8–0x8007A5E4). The
  path pointers at +0..+0x0C and +0x38 onward are local. At 0x800795A4
  a fish must be jumping with +0x49 set, damage 0x10000 and height
  more than 1000 above its AI +8. At 0x8007E624 Tok checks whether
  George is within 7000 before starting the camera at 0x8007E6A0.
  In cat2 guest death at T1726 reset its path to 0. Both had path 2
  and George at (27040,95868,10240) again by T1921/1891.
- duofinal (simultaneous) and swapfinal (host acting, guest idle) seeded
  15 spirits once at T60. Both clients reached 33 and one orb. In
  swapfinal host Tik dialogue began at T1366. Guest stayed at
  (88646,94547,9696), camera 0, until its scripted approach at T2600.
- tok used guest virtual flame on fish 46, 45, 44 and assisted escort
  positions, then kept the guest beside Tok during the native return.
  Guest camera 9 at T2611, dialogue with mask 2 at T2716, gameplay by
  T3046. Host got mask 2 by T2746 without leaving spawn or interrupting
  gameplay. Host approached at T3600 and spoke to Tok. Both still had
  one total orb. Dialogue text and visual framing were not captured.

Skelos Badlands (level 31, index 10), 2026-12-21. Seen in isolated host and
guest runs unless marked as disassembly:

- Objective bits at 0x80067148 and in the orb mask: 1 = lizard round 1,
  2 = round 2, 4 = bones. 0x80066FEC counts bones. Groups at 0x800670E0:
  2 = round 2 lizards (29,31,33,35,38,39,41,44), 3 = round 2 villagers,
  4 = round 1 lizards (165-172), 5 = round 1 villagers (157-164).
- NPC 52 (type 0x62) owns both rounds. It reads the group counts at return
  addresses 0x8007D520 and 0x8007D568, sets the bit, zaps at 0x8007D5CC,
  then queues AI +5 = 2 and enters state 94 (walk to the second post). AI
  +2 is the dialogue line, +5 the pending branch (nonzero starts on
  approach). AI +0x3C is the bridge's terrain animation (0), -1 once
  started. AI +0x44 marks one-time steps: 1 = round 2 lizards awake
  (0x8007D7B4), 2 = villagers swapped (0x8007D8BC), 4 = line 5 after a
  reload, 8 = moved.
- Its introduction runs states 93, 90, 92 and 91. State 90 lasts about 250
  ticks in single player with camera 9. It is not a hang.
- Lizards (type 0x49): 5 = hit, 4 = eating a villager. State 4 locks Spyro
  (0x8006A1FC), then 10 and 11 play the scene and reload the level.
- Toads (type 0x59: 8,12,14,20,21,45,46,49): 4 = hit. The hit spawns the
  bone (type 0x65, AI +0 = its toad). Pickup at 0x8007E7DC reads only the
  local Spyro and sets the toad's AI +0x1C. A reload removes a toad with
  that word set. Update radius 32, so a distant toad freezes in state 4.
- NPC 56 starts the bone reward when 0x80066FEC is 8 and bit 4 is clear
  (0x8007DB54), then zaps at 0x8007DB2C. Skeleton 151 plays the closing
  scene and locks Spyro.
- levels/skelos.c keeps NPCs 52 and 56, the skeleton, the toads and the
  introduction's eggs local. It shares hits, bones, the bridge, round 2 and
  one claimed finisher per objective. The others get the orb where they
  stand and hear the reward when they approach.
- Runs in .ignore/skelos: n_b (4 + 4 bones), n_blate and n_late (late
  joins), n_h and n_g (both rounds, each role finishing), n_f (defeat),
  n_bd (death with a bone on the floor), tie_b (last two bones at once),
  tie_l1 and tie_l2 (4 + 4 lizards), n_solo. Positions, health and pad were injected. Toad 14 needed
  injected damage. n_f and the tie runs injected hits or pickups. Not
  checked: two last lizards hit on the same tick, rendering, level exit and re-entry, power-up gates, rocket,
  sealed chest, ? vase, cacti and the 400 gem total.
- Native reloads bring back the lizards of an unfinished round and clear
  their collected bits. The 'L' summary of a client that did not reload used
  to kill them again. Lizard deaths now travel in the Skelos message with an
  attempt number. A defeat, or a death with nobody else at the fight, opens
  a new attempt. Clients that did not reload restore the lizards from a copy
  taken when the level loaded. Round 2 lizards wait in state 50 until their
  AI +0x64 is 0 (0x8007D898).
- The defeat scene lasts about 180 ticks. Its lizard must not be overwritten
  meanwhile or the scene never ends. A player in it must not stream lizards
  or villagers either.
- Runs d_solo, d_duo, d_die, d_keep, d_near, d_far, d_late and d_r2 cover
  defeat, death, a partner fighting, beside the fight or far away, joining
  mid-round, and round 2. d_r2 injected the round 1 bit. Hits were injected.
- Round start: a lizard in state 0 with Spyro within 8000 and above it sets
  AI +0x3C to 1 and moby +0x4A to 0xFF for its whole group (0x8007C26C to
  0x8007C3FC). AI +0x34 then counts down to its emergence. AI +0x1C is the
  spawned mound (type 0x47), valid only on the local client.
- After a native reload in round 2 only lizard 29 has a nonzero +0x4A (24),
  so only 29 starts the group. With 29 shared as dead the round never
  started. The owner's two games showed that state. Clients now send whether
  their round is dormant or running. A round with kills that nobody runs for
  120 frames opens a new attempt. A returning client gets the running fight
  from its partner. AI +0x1C is never copied.
- 2027-01-02: the three objectives use `native/shared/challenge.c`. Isolated pairs of the old and the new build
  covered both rounds with each role finishing, ties, a defeat, late joins, a partner far away or leaving, and the
  bones. Hits and positions were injected. When the starter or the finisher died, the old build lost the
  round in 3 of 3 repeats and the new one kept it. An injected hit only lands once the lizard is out of the
  ground, so repeat it every few ticks.
- Runs x_dead and x_back (29 killed, then both or one die), x_user (the
  owner's state, injected) and x_hand (return to a running round 1). The
  lizards emerged without injection. Hits, deaths and positions were
  injected.
- Lizard counter: 0x8007C470 sets 0x80066F30 to the group (4 or 2) only on
  the client that starts the round. The lizards then write 8 minus the living
  to 0x80067084. 0x8007D538 clears the group only for the finisher. The mod
  sets it for players at the round and clears it when someone else wins.
- After its first bite a lizard's path has ended. The mod used to put it back
  in state 1 for distant players; it then walked off the floor to z 0 and
  could not be killed (owner's lizard 39, reproduced with 33). It now waits in
  state 2. If nobody is at the round, the round starts over without a scene.
- Round 2 villagers sleep in state 50 with AI +0x4C = 2. 0x8007D9C4 wakes
  them once: AI +0x4C = 0, z +0xFA0. Never stream a sleeping one.
- Runs y_far and y_ret (both leave, then return), z_hud (late guest),
  x_vil (villager wake). Hits and positions were injected.

## Breeze Harbor (level 33), two-client audit, 2026-12-22
Static facts come from the NTSC-U overlay disassembly. Runs used isolated host
and guest games in .ignore/breeze with injected positions, pad and hits. The
results marked **Seen** in this list are from before the fixes. The fixes and
their checks are in the next list.
- Orb mask 3: bit 1 is the gears (Fisher, moby 99), bit 2 the mines (Goggle,
  moby 100). Progress flags use the same bits at 0x80067148.
- Mines, type 0x16F: 7, 8, 12, 13, 89, 90, 93, 94. 0x80067084 counts those left.
  Only the native explosion (0x8007DB88) decrements it. **Seen:** with the
  mines split 4 and 4, or 5 and 5 after overlapping hits, all eight were gone
  on both clients, the counters stayed at 3 or 4 and no orb was awarded. A
  death reload did not repair it: the mines returned for 106 frames and were
  removed again, with the counter still at 4. One player killing all eight got
  the orb, and it reached a distant partner without moving them.
- Gears, type 0x20, 50 in mobys 39 to 102. 0x80066FEC rises only on the client
  that touches one (0x800798C0). Boarding zeroes it at 0x8007F5AC. **Seen:**
  a failed ride natively restores all 50, then the partner's summary removes
  the ones already taken. The next ride passed those places with the counter
  at 0, so 50 cannot be reached. Same with host or guest riding.
- Trolley, moby 26, type 0x173. +0x49 is 1 boarding, 2 riding. The riding
  update at 0x8007F5E0 pulls the local Spyro without checking who boarded.
  State 0x60 or more makes Fisher zap the player (0x80080BC0). **Seen:** a
  partner near Fisher was pulled onto the track on every ride. A partner at
  the level entrance was not pulled, but went to state 3 and reappeared at
  Fisher's checkpoint when the rider failed.
- Fisher awards at 50 gears and Goggle at 0 mines through an automatic
  dialogue. **Seen:** with a partner beside the NPC, spyro_mp_world_refuse_dialog
  refused it. The progress flag was set but the orb was not. Talking with
  Triangle afterwards, once the partner had left, gave the orb. Alone, or with
  the partner far away, the award was automatic. The gear runs injected a count
  of 49 after the first gear.
- Lift controllers, type 0x405: 25 water (fire 10, animation 7), 27 airship
  (fires 23 and 24 lit, enemy 22 dead), 38 catapult (fire 19, animation 9).
  Controller 27 calls the camera sequence 0x8001F24C while +0x49 is 1.
  **Seen:** a partner at the level entrance had camera mode 9 for 132 frames.
  The ship reached z 20449 on both clients.
- Catapult 38 launches the local Spyro in state 1 (0x80081A6C to 0x80081B70)
  without checking the platform. **Seen:** a partner standing about 1900 units
  from the pad was launched with the user. A partner 20000 units away was not.
- Fire 2 starts whirlwind 3 and 4 and burns out after about 209 frames. Fire 14
  with enemies 15 to 17 dead starts airboats 37 and 87. **Seen:** water,
  whirlwind and airboats reached the same state on both clients. With both
  players beside the fires, fire 2 stayed lit and controller 25 replayed its
  animation once.
- Fires, type 0x17B, keep a pointer to their local flame at AI +0. Streaming it
  can make 0x80080554 write to an unrelated actor on the other client. Static
  reading only.
- Not tested: exit and re-entry, sealed chests 212, 217 and 227, a full 50-gear ride and anything visual.

Fixes in `levels/breeze.c`, same day. **Seen** in the same isolated runs:
- The trolley, its track, the gears, both NPCs, the fires and the lift
  controllers run on each client. A partner beside Fisher or at the entrance
  was not moved or reset by a ride. A failed ride left 50 gears for the retry.
  Two players rode at once with separate counts.
- A room message carries the mines destroyed. The last contributor gets the
  zap and the orb, everyone else holds the counter at 1 and receives the orb.
  Passed with mines split 4 and 4 in both roles, the last two struck together,
  both players on the same last mine, a death before the end, a partner who
  joined about 13 s late, and a winner who disconnected on the last mine (the
  host took over the reward).
- 0x80067084 reads one more than the mines left while a partner is present,
  so the native decrement cannot reach 0 on two clients. The level HUD update
  (0x800711D0, overlay 17) shows 8 minus this word. **Seen** in the owner's
  game: the guest had the orb, counter 1 and HUD 7/8, the host 0 and 8/8. The
  mod now gives the HUD the real count and sets the word to 0 with the orb.
  Both clients then showed every step to 8/8 in isolated runs.
- Both NPCs awarded the orb with a partner beside them. AI +2 moves to the line
  after the reward (Fisher 2, Goggle 1) when the orb arrives from the partner.
  The gear award used an injected count of 49.
- Fires send a count of local lightings. The receiver sets damage 0x10000 so
  its own fire makes its own flame. A fire's +0x18 bit 0x10000000 puts it out.
  Fire 19 followed the same on and off frames as a solo run.
- Controller 27 with +0x49 set to 2 raises the ship without the camera. Only
  the player who completed the last condition saw the camera. A late joiner
  got the lit fires and the raised ship.
- The catapult launched only its user, with a partner about 1900 units away.
- While the local trolley is idle, it is drawn under a riding partner and put
  back before the native update. The position followed the ride. Not checked
  on screen.
- Cannons are type 0x10E (5, 91 and 92; Zephyr 12, 21 and 26). +0x49 is 1
  boarding, 2 occupied, 3 enemy crew. State 1 fires once at 0x8007A988, then
  state 2. The ball is a dynamic moby, type 0xC2: AI +0 velocity, +0xC gravity,
  +0x10 lifetime, +0x12 damage, +0x13 camera shake. States 0 flight, 0x62
  burst, 0x63 debris. Update 0x80074DA4, spawn 0x80082B18. Zephyr has the same
  code at 0x800757C0 and 0x80081630.
- `actors/cannon.c` shows a partner's balls as copies with +0x12 and +0x13
  at 0. **Seen** in both levels with state 1 injected: same path and same burst
  point on both clients, no second real ball. A streamed cannon state 1 is
  applied as 2, or the receiver could fire a real one. Not checked on screen.

## Zephyr (level 34) audit, 2026-12-22

NTSC-U, overlay `level_34`. Addresses come from the disassembly. Lines marked
**Seen** were observed in isolated host and guest runs with injected positions,
injected hits on some props and virtual pad input. The fixes are listed below.

- Level index 13, orbs 0x80069FDD, talisman 0x8006B271, 400 gems. 0x80067148
  uses the orb bits: 1 five cowleks, 2 seven cowleks, 4 Juliet, 8 Professor 53.
  It stays 0 on a client that receives the orb from the partner (**Seen**).
- Moby update 0x8006F8E0, spawn 0x80080B20, 237 fixed mobys.
- Bo Peep is moby 28, type 0xC3, update 0x8007D958. The cowlek counter is
  0x80066FEC and its previous value 0x800671C4. At 5 or more with bit 1 unset,
  or at 7 with bit 2 unset, she queues an automatic talk (AI +5 = 2) and zaps
  the local Spyro in front of her through 0x8001F524.
- Cowleks are mobys 27, 29 to 32, 128 and 129, type 0xC4, update 0x8007DD54.
  AI +0x5C penned, +0x50 waypoint (negative: test the pen), +0x34 pen box,
  +0x4C path. The counter changes near 0x8007E04C (+1) and 0x8007E070 (-1),
  only when the local update changes +0x5C.
- Seeds are mobys 49 to 52, type 0x12B, update 0x8007789C: state 1 carried,
  2 spat, 3 flying to AI +0x10, 0x63 landed. Plants are mobys 39 to 46, type
  0x12E, update 0x8007FDE0, terrain animations 4, 3, 1, 0, 2, 7, 6 and 5:
  state 1 start, 2 growing, 3 grown, 4 shrinking after flame 0x10000.
- Professors 53 (orb 8) and 55 (first seed), type 0xC5, update 0x8007ED20.
  State 5 ends a dialogue and spawns seeds at 0x8007F064 and 0x8007F12C.
- Juliet is moby 48, type 0x138, update 0x80078A84, with a camera through
  0x8001F4A4. Romeo is moby 47, type 0xBE. 0x8006AC01 is set at Juliet.
- Soldier 56 watches munitions building 38 (type 0x1ED). Its destruction runs
  a camera, terrain animation 8 and prop 131, then he gives the talisman.
  Moby 206 (type 0xCE, update 0x8007B2E8) runs a camera through 0x8001F24C.

Failures found before the fixes (**Seen**):

- Cowleks penned by both players: four by one and three by the other gave
  counters 4 and 3 with all seven penned. No orb and no zap on either client.
- After a partner died and reloaded, a penned cowlek became loose on the host
  while its counter stayed at 3 (two of two runs).
- Bo Peep with a partner beside her: one of three runs reached 7, zapped the
  player and set both flags without awarding an orb. Recovery was not tested.
- Professor 53 with a partner near: his dialogue end repeated and spawned
  seeds every 12 ticks, 58 in one run. With the roles swapped there were four
  and the conversation repeated. With the partner far, one dialogue and no loop.
- The professor's "start over" with a partner beside a plant cleared the
  terrain only for the asker. The partner kept the plant raised, and its
  stream set the asker's plant back to state 3 with flat terrain. With the
  partner far, both clients reset.
- A player who dies reloads the plant as state 3 with its terrain flat (two of
  two runs, still flat after 470 ticks beside it in one).
- A late joiner found a grown plant flat for the whole run, about 740 ticks
  beside it, and its seed already used (two of two runs). With the host far
  away, the joiner's plant state 0 also overwrote the host's state 3.
- Breaking 206 took the camera of a partner at the level entrance (three of
  three runs, about 86 ticks) but not of a partner beside it (one run).
  Building 38 took it for 184 ticks from a nearby partner (one run), a distant
  one (three of four runs) and a late joiner (one run).
- Juliet's scene ran for a partner standing beside her for about 434 ticks.
  The partner was within automatic talk range.
- Romeo restarted the speaker's camera when a partner was near (one run).

Working (**Seen**): orbs 1, 4 and 8 and the talisman reach both clients. Seeds
49 to 52 were picked up and spat natively, and plants 39, 41, 42 and 44 matched
on both clients when both were in the level while they grew.

### Zephyr fixes

`levels/zephyr.c` runs NPCs 28, 47, 48, 53, 55 and 56, plants and
target 206 on each client. A room message shares penned cowleks, grown plants
and breaks of 206. Everything below was **Seen** in isolated runs with the
same injections as the audit, not on screen.

- Cowleks: setting AI +0x5C and +0x2C to 1 makes the native update place one
  in the pen and count it, as a checkpoint does. The counter is held at 4 or 6
  except for one winner. Orbs 1 and 2 were awarded once, only the winner was
  moved, and both clients ended at 7. Checked with the host and with the guest
  as the last player, and with a partner beside Bo Peep.
- HUD 0x8006F7D8 (overlay 18) prints the counter and gets the real count.
- Bo Peep's AI +2 is 3 after five and 4 after seven (+5 is then 0xFF).
- Writing state 1 to a plant plays its growth. A late joiner, a player who died
  and one who chose "start over" all got the plants back, with matching ground.
  Plants far from the player grow when approached. Flame damage is 0x10000 at
  +4 of the terrain object, at [0x800673E8] + 4 * animation + 4. A plant
  flamed back went down on both clients and returned the one seed planted there.
- The level has seven seeds: 49 to 52, one from professor 55 and two from 53.
  A professor gives his once per load. Asking again only offers "start over"
  (AI +4 = 2, +2 = 4), which reloads the level. There is one of each for the room: free, held, moving or
  planted, with a change count and the player who made it. The local Spyro's
  held moby is 0x8006A138, its mouth state 0x8006A15C (1 and 2 grab, 3 holds,
  4 spits) and its timer 0x8006A164. The seed's own state is 1 while held.
  State 6 is ignored by the native update and is used to show a moving seed.
- **Seen** for seeds: carrying, spitting and planting by the host, both players
  biting the same one in the same moment (one kept it, the other's mouth was
  emptied), a holder dying or disconnecting (it went back to its place), a late
  join after two were planted, a flamed plant, and "start over" (planted seeds
  stayed, no extra ones). A seed that leaves the level goes back to its place.
- Professor 53 with a partner near: two seeds in the room, one conversation.
- Target 206 is the "?" jar, type 0xCE, in Zephyr (206), Skelos Badlands
  (111, update 0x80081070) and Shady Oasis (173, 0x80078488). The first two have
  three jumps and a final break, Shady has four and the break. The next
  place is halfword +2 of the path at AI +0, outside the streamed AI block.
  `actors/jar.c` shares the break count and each client replays it without
  the camera (0x8001F24C is skipped). At that call the jar is in s5, in Shady
  Oasis in s4.
- Its gems are dynamic, one per fixed marker of type 0x80 (+0x3A = the marker).
  Shady drops 6 x 2, Zephyr 5+1+10+1+10+10+10. A gem that is already flying
  to the player still calls AddGem (0x80039678) about 20 frames after the mod
  removed it for a partner's pickup, which counted it twice. `s_gem_counted` skips that call.
- An idle jar has moby +0x4A = 0x1E and is not updated from far away, so the
  replay never read its damage and the jar stayed at the old place. +0x4A =
  0xFF updates it at any distance. **Seen** in both levels, with injected hits
  by host and guest and the partner near or far: every jump and the final
  break on both clients. In Zephyr both gem totals reached 27.
- Balloons with a jar are type 0xD0 (199 and 224, only in Zephyr, update
  0x8007658C). Only the balloon, a sphere 2240 units above the moby, takes
  damage. The jar below it bursts the ball without effect. State 1 is the
  fall. A closer partner streamed state 0 and undid the hit, so a falling one
  is now kept and always sent. **Seen** with real cannonballs aimed by the
  test, host and guest shooting, partner near and far: it fell on both, with
  one gem each.
- Building 38 destroyed by someone else: animation 8, prop 131, 0x800671C0 and
  the soldier's AI +0x24 are set without the camera. A late joiner had none.
- Juliet and Romeo moved only the speaker's camera.
- Alone in the level, death still resets pens and plants, as in single player.

## Scorch (level 41) audit, 2026-12-22

NTSC-U, overlay `level_41`. Addresses come from the disassembly. Lines marked
**Seen** were observed in isolated solo and host and guest runs with injected
positions, hits and deaths. The failures below were
seen before `levels/scorch.c`; the fixes are at the end of the section.

- Level index 15, orbs 0x80069FDF (two orbs), talisman 0x8006B273, gems
  0x8006AC40. 0x80067148: bit 1 Hunter, bit 2 Handel. It stays 0 on a client
  that receives the orb from the partner (**Seen**). Moby update 0x8006F640,
  spawn 0x8007E998, HUD update 0x8006F458 (mode 0x80066F30: 1 monkeys with
  count 0x80066FEC, 2 flags with count 0x80067084). 213 fixed mobys, 11 more
  from setup.
- Hunter is moby 45, type 0x1B9, update 0x8007D410. AI +0x3C monkeys in order
  43, 39, 38, 42, 40, 41, s16 +0x54 count, +0x56 timer. States: 0x5C walking,
  0x5E under a tree, 0x5F catching (counts), 0x5D reward, 6, 7 and 0x61 hit by a
  coconut, 0x5A and 0x5B retry. The first hit gives a retry, the second reloads
  the level at the checkpoint (**Seen**). He sets camera mode 0x18.
- Trees are mobys 32 to 37, type 0x1AC, update 0x8007B404, charge 0x20000.
  Monkeys are 38 to 43, type 0x1A8, update 0x8007A954, AI +0 tree. Trees in
  route order: 37, 33, 32, 36, 34, 35 (**Seen**).
- Handel is moby 48, type 0x1AF, update 0x8007CDDC. AI +0x40 lists flagkeepers
  30, 19, 9. He takes a flag when a keeper in state 7 has AI +0x38 below 4, and
  counts keepers with +0x49 = 0x0B. 0x8006ABF8 and 0x8006ABF9 record one and two
  returned flags. Three set bit 2 and award the orb (**Seen**).
- Flagkeepers are type 0x1A6, update 0x800787E4. Superflame 0x100000 drops one:
  state 2, 6 waiting to talk, 0x1E dialogue, 7 chase, 0x5B and 0x5C delivery,
  0x5D done. Chase path AI +0x2C, index +0x38. AI +0x60, +0x74 and +0x80 point
  to locally spawned mobys (flag, 0x23C, aim marker). AI +0x78 points to
  0x801909DC, a busy word shared by the three keepers.
- Levers are mobys 49, 50, 51, type 0x17E, update 0x80077FEC, damage 0x30000. AI +4 is the door,
  +8 the flag controller (8, 18, 31, type 0x1AB, update 0x8007B03C). Door pairs
  are 46 with 52 and 47 with 53, +0x49: 2 closed, 1 opening, 4 open. Lever 51
  plays terrain animation 1 up to frame 0x1D, removes Greta (moby 4) and starts
  whirlwind 62 (type 0x400, state 1) (**Seen**).
- Greta is moby 4, then 156 for the talisman, type 0x1B0, update 0x8007D364.
- Skill point: trees 157 to 161, 163 and 164, type 0x1F9, update 0x8007E074,
  charge 0x20000. The shared counter is at 0x80194530. At 7 it sets 0x80064714
  to 3 (**Seen** solo).

Multiplayer failures before the fixes, all **Seen**:

- Lever 51 hangs both games if Greta was already removed. A pressed it, died and
  pressed it again. The network replays Greta's despawn after the reload, then
  the flag code at 0x8007B36C despawns her a second time and 0x8004132C loops
  forever at 0x8004134C. Two runs out of two; the same steps solo work.
- Hunter's sync can overwrite a catch when the partner stands near him. The
  monkey is gone but the count stays (2 of 6 and 5 of 6 in two runs), so the
  challenge cannot advance. Three runs with the partner at the entrance worked.
- A partner who walked up to Hunter during the reward camera replaced his state:
  the award dialogue turned into a new round, with bit 1 set and no orb.
- Hunter's cameras reach a partner at the entrance: modes 9 and 0x18, and mode 9
  remained after the end. Hunter's second hit also reloads the partner's level.
- A flagkeeper shot with the partner closer to the pole returned to state 0.
- A chase stalls when the partner is closer to the keeper than the player
  leading it, for example someone waiting at Handel, whose area the path crosses.
- Two chases at once: the second delivery counted 2, then the other client's
  Handel restored 1 and the keeper went back to state 7 at index 8. The partner
  also got the delivery camera, modes 10 and 11, in the middle of a chase.
- Each lever takes the partner's camera (mode 9, about 3.3 s) at any distance.
- Skill point trees only count for whoever charges them, plus some replays. With
  all seven broken between two players the counters ended at 4 and 5.
- A death or late join leaves doors 46 and 52 closed for that client while the
  partner has them open. Pressing lever 49 again opens them. A late joiner sees
  whirlwind 62 only on approaching it.

Verified: the full monkey challenge and one flag delivery with a distant partner,
the Handel orb and the partner's later talk (flags 19 and 9 injected as already
returned), levers and doors with both players present, a chase abandoned by
death. Keeper dialogues were skipped by setting state 0x1E, because the probe
could not open them. Not tested: disconnects, Greta's talisman, bomb hits on the
partner, all three natural chases in one run, talking to Hunter after the
partner's orb, native routes, 400 gems, re-entry, visuals.

More native facts, from the disassembly:

- States 0x63 and up do nothing in Hunter's update (0x8007D410) and in the
  flagkeepers' (0x800787E4), so a copy can hold 0x63 and only take poses.
- Checkpoint restores use bit 7 of +0x49. 0x80 on a lever keeps it down and
  inert and sets anim 1 to frame 0x1D for lever 51. 0x81 on a flag puts it up at
  once. The restored states are saved with 0x8004C214(address, size, 0x8006718C).
- 0x8001F2E4 only ends camera modes 9 and 10. Hunter's mode 0x18 ends by clearing
  the request at 0x80067FEC (**Seen**).
- A returned keeper has +0x49 = 11, state 0x5D, and stands at the last point of
  the path at AI +0x84. Handel counts the 11s only while bit 1 of 0x80067148 is
  clear, then gives the orb at three. 0x8006ABF8 and 0x8006ABF9 mark one and two
  returned. +0x49 of a keeper: 1 before Handel mentions it, 2 takes the flag.
- A skill point palm holds its coconut in AI +0 until it is charged. Coconut
  +0x49 = 2 gives the skill point and a life when it lands, 1 only falls.

Fixes in `levels/scorch.c`, 2026-12-22. Every scripted actor is local. Players
share facts, and whoever talks to Hunter or a keeper leads it at any distance.
Checked in isolated host and guest runs, with positions, damage and keeper
dialogues injected as in the audit (**Seen**):

- Hunter: 6 of 6 and one orb with the partner beside him, walking up during the
  reward camera, or joining mid-challenge. A partner's palm charge feeds him. The
  leader failing, dying or disconnecting gives the partner a fresh challenge and
  does not reload their level. Two claims at once: the lower slot keeps it.
- Hunter's reward goes to whoever charged the palm of the sixth monkey. The
  leader stops in state 0x5F with five counted (AI +0x54) and offers it. The
  other client resumes that state, so its own Hunter counts six, zaps and gives
  the orb. Seen with the finisher as host and as guest. Without an answer the
  leader finishes alone (**Seen** with the finisher's messages blocked).
- Everyone within 9000 units of a palm gets camera mode 0x18 with the leader's
  current monkey at 0x80067FF0, and loses it on leaving or at the end (**Seen**
  in the camera fields; framing not checked). In that mode Hunter's update also
  restarts the round when Spyro is below AI +0x58, even in state 0x63, so
  copies hold a very low value there.
- The same players see the round's counter: mode 0x80066F30 = 1 and the count at
  0x80066FEC, copied from the leader. **Seen** from 0 to 6 on both clients, off
  on leaving the palms, at the end and after a death. Mode 1 replaces the tree
  counter (mode 2), as in a native round. Nobody has looked at the drawn HUD.
- Keepers: a partner at the pole or at Handel, two chases at once and one after the
  other. Two simultaneous last deliveries gave one orb scene. A leader's death
  leaves the keeper at its landing spot and the partner led it from there.
- Levers: no camera for the partner. Doors, flags, anim 1, Greta and whirlwind
  62 match after a late join and after a death, with no hang.
- Palms: four and three between two players gave 7 and the skill point to both. Only
  whoever dropped the last one got the life.

Not tested: real superflame shots, natural keeper dialogues, Greta's talisman,
three or more players, 400 gems, re-entry and visuals. Bombs thrown in a chase
are only drawn for the player leading it.

## Fracture Hills (level 44) audit, 2026-12-22

NTSC-U, overlay `level_44`. Addresses come from the disassembly. Lines marked
**Seen** were observed in isolated solo and host and guest runs with injected
positions, damage, talk requests and deaths. The failures below were seen before
`levels/fracture.c`; the fixes are at the end of the section.

- Level index 18, orbs 0x80069FE2 (three orbs), talisman 0x8006B276, gems
  0x8006AC4C (400). 0x80067148: bit 0 Hunter's Earthshapers, bit 1 Krista, bit 2
  the Alchemist escort, the same values as the orb bits. It can stay clear on a
  client that receives the orb from the partner (**Seen**). Moby update
  0x800703B0, spawn 0x80080480, HUD update 0x800702D8 (shows 6 minus
  0x80066FEC). 252 fixed mobys, 265 after setup.
- Satyrs are type 0x8A, update 0x80079484, mobys 57, 50, 56, 51, 52, 53 in guide
  order. State 0 stone (damage 0x30000), 1 camera 12, 3 release (count++ at
  0x800798C4), 4 song (camera 10), 2 free. States 1, 3 and 4 write the lock word
  at 0x8006A1FC, so they hold the local Spyro. The song ends by starting terrain
  animation count - 1, plus 6 on the sixth. Shells are mobys 161 down to 156,
  type 0x1BB (**Seen**).
- The satyr count is at 0x8019168C, reached through each satyr's AI +0x20. It
  lies inside satyr 50's own AI block (+0x4C), so snapshots of 50 overwrite it.
  +0x49 = 1 is saved by a checkpoint and restored at 0x800794DC. A count of 5
  sets 0x8006ABFA, 6 sets 0x8006ABFB and 0x8006ABFC. Only animation 5 has a
  collision track.
- Fauns are type 0x85, update 0x80076B68: 59 Lila, 60 Krista (orb), 61 Spinner
  (silent once bit 1 is set), 62 Sheila (talisman, opens the portal) (**Seen**).
- Door 63 is type 0x11B, update 0x8007C244, and rock doors 65 to 68 are type
  0x1EC, update 0x8007C2EC. All need supercharge damage 0x440000. Gate 241, type
  0x1D2, needs 14 kills. The skill point counts three supercharged laps and sets
  0x8006470F (disassembly only).
- The Alchemist is moby 46, type 0x8D, update 0x80079CA8. AI +0x24 path (37
  points), +0x28 Hunter, +0x30 attacker, +0x3C return path. States: 1 and 2
  talking, 3 walking, 4 potion, 5 attacked, 6 defeated, 0x21 leaving. Accepting
  stores a checkpoint; defeat reloads it through 0x8004C1AC (**Seen**).
- Earthshapers 38 to 44 are type 0x86, update 0x80076CEC. AI +0x24 Alchemist,
  +0x44 Hunter. State 7 then 0x5E is a shove, which lasts about 40 ticks
  (**Seen** solo). States 9 and 0xA are stunned by an arrow; a headbash
  (0x80000) leads to 0x62 and the despawn.
- Hunter is moby 45, type 0x89, update 0x800785B0. AI +0x3C lists targets 38, 42,
  43, 41, 44, 39, 40; +0x64 cursor, +0x60 limit, +0x74 rock 64. Being freed sets
  bit 2 and relocates the local Spyro through 0x8001F524 to 130467,143517. State
  0x63 is a missed bash and reloads the level. When group 1 is empty (0x80039218)
  he relocates Spyro to 113347,117288 and awards the orb (**Seen**).

Multiplayer failures, all **Seen**:

- Freed satyrs are lost to a client that dies or joins late. With two freed, the
  guest died and restarted with count 0 and every layer closed, while satyr 57
  arrived already free. Freeing 56 then gave host 3 and guest 1. It cannot free
  57 again, so its count cannot reach 6 (deduced, not run to the end). A late
  joiner got count 2 but only the layer whose song was still playing, and its
  stone copy turned satyr 57 back to stone on the host. The host dying after all
  six got a closed temple while the guest kept it open.
- An Earthshaper shoved by one player recovers when the partner is closer to it:
  about 4 ticks instead of 40. With the partner beside the Alchemist, six shoves
  in a row did not stop the attack and the escort failed.
- Failing the escort runs the defeat camera (mode 9) and reloads both clients,
  even with the partner at the entrance.
- Completing the escort takes the distant partner's camera (modes 9 and 11) and
  teleports them to Hunter.
- After the first orb, both players beside Hunter make him alternate between
  +0x49 1 and 2 every tick. A round already accepted by the host was undone and
  only started when the partner talked to him.
- Finishing the bashes teleports the distant partner to Hunter's end point and
  opens the award dialogue there too. A missed bash takes their camera (mode 9)
  and reloads their level; it also happened to a late joiner at the entrance.
- Every satyr locks the partner and takes their camera (modes 12 and 10) for
  about 400 ticks at any distance, with either player freeing it.

Verified: six satyrs freed alternately, by one player, or two at once, ending
open on both; the escort with a distant partner; seven bashes by one player and
split three and four; the partner dying in the middle of the bashes; Krista's orb
and Sheila's talisman reaching both, and the partner talking to each afterwards.
The non-finisher can also be the one who claims the escort orb. Totals matched
(orb masks 4, 5 and 2, talisman 1).

Skipped steps: satyr, door and bash damage was written directly, headbash was
granted, most Hunter runs moved the Alchemist straight to the end, and the
distant defeat started from an injected state 6. Discarded as probe artifacts: a
satyr left stone after teleporting a locked player, and a defeat stuck in dialogue
with a faked attacker. Sheila gave no dialogue to a partner while the first player
stayed beside her; the injected talk queue lacks the Triangle bit that
`on_talk_check` requires, so this needs a real press.

Not tested: disconnects, the 14 kill supercharge and its routes, skill point laps,
the natural arrow and headbash timing, three or more players, 400 gems, re-entry
and visuals.

More native facts:

- Hunter's thanks give the orb only with bit 2 of 0x80067148 set. Without it he
  talks and the orb is never awarded (**Seen**). AI +5 = 2 queues that line.
- The Alchemist's defeat scene (state 2, +0x49 = 0x65) waits for the attacker's
  animation. Shoving the attacker then leaves the scene there for good (**Seen**).
- A satyr scene lasts 36 ticks in state 1, 31 in state 3 and about 350 in state
  4. Notes follow the path at the satyr's AI +0x24. The first one carries the
  satyr count in +0x49 and opens that layer when it lands (0x8007ADB8). With
  +0x49 = 0 a note only flies (**Seen**).
- Shells go from state 0 to 2 once, then 1 and the despawn. Writing 2 again
  restarts the burst every tick (**Seen**).
- 0x8004C214(address, size, 0x8006718C) keeps a value for the next checkpoint.

Fixes, in `levels/fracture.c`:

- Satyrs, shells, the Alchemist, Hunter, Earthshapers 38 to 44 and rock 64 run
  locally. Terrain animations 0 to 6 are no longer forwarded.
- A satyr breaks out for everyone when someone burns it. The burner plays the
  native scene. The others run states 0x71 to 0x73, which the native update
  ignores: shards (type 0x98), the same animations and eight notes (0x96), with
  no lock or camera. The count and the layer still wait for the end of the song.
  If the burner leaves or reloads halfway, the satyr counts as freed.
- The room shares the freed satyrs. Each client derives the count, the layers,
  the shells and the 0x8006ABFA bytes from them, also after a death or late join.
- Whoever talks to the Alchemist or Hunter leads him and the Earthshapers. The
  others see copies in state 0x70, which the native updates ignore. A leader who
  reloads keeps the claim on them until the checkpoint takes the challenge up
  again, but not on the Earthshapers: during the reload and the retry dialogue
  everyone else has live ones. They used to stand still in state 0x70 (**Seen**).
- A copy moved by the mod needs flag 2 in 0x80041538 as well as 4. Without it
  Hunter kept the drawing sector of his start point (961 of 1988 ticks wrong).
  The helper is shared with the trolley in Breeze Harbor, Zephyr's seeds and
  Scorch. This alone did not stop the partner from seeing him blink.
- The blinking came from the zone byte, moby +0x52. ListMobys (0x8004399C) skips
  an actor whose zone is out of sight, and the copy kept the zone of Hunter's
  start point (0x3D) after he walked into 0x36. The pose now carries the leader's
  byte. Wrong on 1901 of 3426 ticks before, 0 of 2655 after, and screenshots of
  the partner following a round show him in every frame that faces him (**Seen**).
- Hunter's line is AI +2, which StartDialog copies to +4: 0 his plea from before the
  escort, 2 the thanks with the orb, 6 the invitation without headbash, 7 with it,
  3 accepted, 8 declined. 0x8003A0D8 forces line 2 while bit 2 is set in
  0x80067148 and clear in 0x80066FF0, which only the client that plays the scene
  sets. After the thanks 0x80078A74-AA8 leaves +2 = 7 or 6 and +5 = 1.
- A released copy used to go back to line 0 or 2 and the load-time facing (0xA4),
  so host and guest had different Hunters. The room now shares that he gave his
  thanks and where he looks. Each client sets 0x80066FF0, +2 and +5 from that.
  Paired runs, **Seen**: the other player's talk opens line 7 and starts the round
  after the thanks, after a failed round, with the guest first and after a late
  join. Positions and the Triangle press were injected.
- A partner's charge or headbash on a copy is replayed on the leader's actor.
  The copy uses state 0xA while the leader's is stunned, so the native headbash
  test applies. Shoves are ignored during a defeat scene.
- The rest of the room gets the result without the zap, the camera or the reload.
  Anyone can claim Hunter's orb or start his round, and either orb can still be
  claimed if the winner left before the thanks.

Rerun in host and guest pairs after the fixes, all **Seen** to pass: a guest death
with two satyrs freed, late joins with satyrs freed and during the bashes, two
songs at once, the talisman from a guest who had died, an escort with both players
shoving, a guest-only claim of the escort orb, both players accepting at once,
escort and bash defeats with a distant partner, the leader dying in the escort,
bashes split three and four, and the partner standing beside Hunter. A solo run
still completes the escort.

Limits: Earthshapers only chase the leader during a challenge, Hunter's arrows are
not drawn for the partner, and a dead Earthshaper vanishes for them without its
burst. Still not tested: real disconnects, real charges and headbashes (the runs
write the damage bits), three or more players and visuals.

### Bash round finisher, 2026-12-23

- Hunter's round ends in state 1 with +0x49 = 0xCA at the end of his path. With
  group 1 empty he zaps the local Spyro in front of him and goes to 0xC8 (0x80078F30).
  He can get there before the last Earthshaper has finished falling.
- Whoever bashes the last one gets that ending. If it was a partner, the leader holds
  Hunter at 0xCB, which does nothing, until it is gone, then names the slot. That
  client places Hunter at the leader's last pose and sets 0xCA. The leader stays put.
- If they die or leave before the thanks, Hunter offers them to anyone after 600
  frames, or at once to a player who is alone. **Seen** with host and guest as finisher, the leader
  finishing, and the offer appearing after the finisher died. Bashes were injected.

## Magma Cone (level 43) audit, 2026-12-22

Level index 17, NTSC-U overlay at 0x80177780, 199 fixed mobys (210 after setup).
Update 0x80071088, spawn 0x8007FEE0, HUD 0x80070CA0, camera 0x80070368. Addresses
come from the disassembly; **Seen** marks what also ran. The mod had no code for
this level at audit time: generic moby streaming and forwarded terrain animations.

- Totals: 400 gems (0x8006AC48), three orbs (0x80069FE1, mask 7), talisman
  0x8006B275. Orb flags 0x80067148: bits 0 and 1 Hunter, bit 2 Chedda. **Seen**
- Moneybags 39 (0xFE, 0x8007AED8), entry 2: 200 gems, paid at 0x8006467A. Paying
  sets elevator 40 (0x10B, 0x8007B10C) to state 1. States: 1 top, 4 descending,
  2 bottom, 3 rising. It moves 0x40 per tick between z 32768 and 13568 for the
  local rider (g_Spyro+0x144), with camera 0x16. It also descends from the top
  when the local Spyro is far below. Nothing calls it up. **Seen**
- Lid 12 (0x401, 0x8007F744), centre 57027,33055,33792. State 0 to 1 locks the
  local Spyro (+0x20C = 0x10000002) and sets camera mode 10, then plays terrain
  animation 1 and goes to 2. State 3 on load restores frame 50. **Seen**
- Bippo 44 (0x13B, AI+0 = 2) waits 120 ticks after lid state 2, saves a
  checkpoint beside them, reloads (0x8004C0C8 / 0x8004C1AC) and gives the
  talisman. The reload lands at 71827,28027. **Seen**
- Chedda 43 (0x13B, AI+0 = 3) offers Party Crashers only once powerup gate 33
  (0x1CC, 0x80077A48) is on. That gate needs two kills. Accepting sets 0x8006ABF8.
  Lava monsters 13-24 (0x128, 0x8007B5A4) add one to 0x80067088 when they rise.
  The branch that reads damage 0x10100000 subtracts one. At zero, Chedda relocates
  the local Spyro (0x8001F524) and awards bit 2 on the talk. **Seen**
- Hunter 34 (0x14A, 0x8007E400) and crystals 35-37 (0x14B, 0x8007EE74). Goal 10,
  then 15 (0x8006ABF9). Round active 0x80066F30, Spyro's score 0x80066FEC,
  Hunter's 0x80067084. Crystal states: 99 idle, 1-4 flight, 5 taken by Spyro, 6 by
  Hunter. Either result relocates the local Spyro to 66955,108051. **Seen**
- The loader 0x8001C734 clears 0x80067084 and 0x80067088.
- Superflame shot 0x1E3: damage calls return at 0x80078D58, 0x80078EAC, 0x80078F50, 0x80079468 and
  0x800794C8, shot in s4. The monsters jump at different times on each client, so a shot could miss for
  whoever fired it and its copy kill the last monster for the starter, who got the award. Copies no
  longer hurt anything in any level. **Seen** before and after, both roles, misses forced (2026-12-26)
- Fauns 7, 9 and 10 (0x13B) play a scene (0x8001F4A4) when Earthshaper 4, 5 or 6
  (0x148) enters the radius AI+0x28 around the target moby AI+0x24. **Seen**
- That faun freezes the Earthshaper with +0x49 = 1. Faun 9 then throws rock 201 (type 0x57, faun
  AI+0x20, update 0x80079C58). State 0 follows the hand, 1 takes the aim, 2 flies, 3 has landed. In state 2
  it hits within 0x280 and writes state 0x63 on the Earthshaper, which despawns. **Seen**
- Streaming the rock broke this: a copy received in state 2 has no aim, falls straight down and its despawn
  removes the good rock on the other client. The Earthshaper stayed frozen in state 0 on both, as found
  in the owner's session (2026-12-26). The rock now runs on every client, and an Earthshaper frozen for 900
  frames dies anyway. The unaimed rock, the three fauns and the timeout are **Seen** with two clients.

Failures before the fixes below, host and guest pairs, all **Seen**:

- Lid: one player landing on it locks everyone, moves their camera, reloads them,
  teleports them to Bippo and opens the talisman dialogue for them. A guest at the
  entrance (21900,93000) was moved in two runs. It also happens guest to host with
  the host beside the lid. The streamed lid state 1 or 2 runs the scene locally.
- Party Crashers, split kills: only the client that reads the hit subtracts from
  0x80067088. With six kills each, all twelve were dead with the leader at 6 or
  more and the partner at -6. A monster left in state 0 by the partner's copy also
  kept rising on the leader and added one per cycle (9 to 13). No orb. After the
  leader died, the checkpoint restored twelve, the partner's old removals took ten
  without subtracting, and the counter stayed at 10. No orb either.
- Hunter, partner near him: in two of three runs the finisher reached 10 and was
  relocated, but no reward dialogue opened and neither client got the orb. It
  failed with the host and with the guest playing. The third run did award it.
- Hunter, distant partner: the streamed Hunter starts the round there too
  (0x80066F30 = 1, HUD, own crystals), without talking. With their score for Hunter
  forced to 8, his next two crystals ended that private round, and the partner was
  teleported from the entrance to 66955,108051.
- Fauns: a partner arriving beside the faun during the scene also gets the camera
  and the lock. A distant partner does not.

Verified, **Seen**: payment and one single charge, the elevator in both directions
and for a late join, the talisman and portal on both, a late join with the lid
closed, a death of each player after the talisman, Party Crashers led by either
player when nobody else hits a monster, and vase gems (95 and 125) with equal
totals. Solo: both Hunter orbs, Chedda's orb and all three faun scenes.

Positions, damage bits, gem totals, kill counters, Earthshaper positions and the
Triangle press were injected. Not tested: real play and flight, both players
accepting a challenge, re-entry after a broken Party Crashers, late joins during a
challenge, the non-finisher talking to Hunter or Chedda, disconnects, three or more
players and visuals.

### Fixes, 2026-12-23 (`levels/magma.c`)

- The vents, lid, Chedda, Bippo, monsters, Hunter and crystals run locally. A room
  message shares facts, who leads each round, kills and Hunter's pose.
- Lid: only the player who closed it gets the scene, reload and dialogue. Others see
  the terrain close and Bippo turned around. If two land together, the lower slot
  keeps the scene and the other is released. Everyone gets the talisman. **Seen**
- Party Crashers: kills are shared and 0x80067088 is the number of living monsters.
  Only the leader is relocated. The challenge lasts while anyone else is in the
  level: a death, or both dying together, keeps the kills. If the leader leaves, the
  lowest slot takes over (Chedda +0x49 = 2, AI+2 = 3, 0x8006ABF8 = 1). A player left
  alone who dies restarts with all twelve, as in single player. Tested with host and
  guest starting it, and with the leader leaving before and after the last kill. **Seen**
- Hunter: the first to accept plays. Others see a copy, may catch crystals for the
  leader and get the orb without moving. Either can then play the round to 15. **Seen**
- Fauns: only the client closest to the Earthshaper gets the camera. **Seen**

- The zap, camera and thanks of both challenges go to whoever ends them; everyone
  gets the orb. Party Crashers: the client whose hit completes the twelve claims it,
  the leader parks Chedda at +0x49 = 3 and lets go, and the claimant takes over. AI
  +0x2C delays the native zap (0x8007BFB0), which leaves time for that. If two last
  monsters fall at once the leader waits 45 frames and keeps it. Hunter: a partner's
  last catch is not counted by the leader. It ends its round and names the slot, and
  that client sets the goal score with 0x80066F30 = 1, so 0x8007E4EC runs there. If
  that player dies or leaves first, after 600 frames Hunter gives the orb to whoever
  talks to him. **Seen** with host and guest as finisher, the same monster hit by
  both, two last ones crossing, the finisher dying at the last catch, and solo.
  Hits, catches and positions were injected.

Native facts: Chedda's +0x49 is 0 talking, 1 camera, 2 challenge running. Bippo's
+0x49 is 0 until they turn to call the player. 0x8003A0D8 gives an orb line when its
bit is set in 0x80067148 and clear in 0x80066FF0. 0x8003A98C refuses to talk when
AI+5 is 0xFF. Moby states from 0x80 up are not updated. 0x80019928(-1) leaves the
level; from the homeworld it takes the portal record index.

Verified in scripted runs, **Seen**: both accepting Hunter or Chedda at once, a late
join in each round, a death of leader or partner, the leader disconnecting in each
round, three players in Party Crashers, leaving and re-entering mid-challenge, the
non-finisher winning Hunter's second orb, one player alone in a room.

Positions, hits, catches and Triangle were injected. Not tested: real play, visuals
of the copies, starting Party Crashers again after re-entering, three players in
Hunter's round. The faun, late join and three player cases ran before the last
edits to the lid and dialogue lines.

## Challenges that outlive their starter, 2026-12-23

If the player leading one of these rounds dies or leaves, the lowest slot near
it goes on from the same point. With nobody near, the native end runs. Hand-over
messages repeat, since messages can be lost. A silent peer stays listed for
about 5 to 7 s, so a disconnect resumes later than a death. Evidence: native
code reading plus scripted two-client runs with injected positions, hits and
shoves. The owner
playtested Hunter's crystals and the Alchemist escort, both fine.

- **Magma Cone, Hunter's crystals:** the count is kept. Host or guest starter
  dying at 5 crystals, the partner finished 10 and both got the orb. A guest starter leaving
  mid-round also passed: the host finished and got the orb. The
  15-crystal round shares the code and was not run.
- **Magma Cone, crystal smoke:** spawned by the function at `*(0x800670FC)`,
  type 0x23, every 4 ticks while a crystal is in state 2, with the eruption at
  2 to 3. The mod spawns it locally for copies, on its own counter.
- **Scorch, monkeys and palms:** caught monkeys and Hunter's route are kept.
  Falling off (Hunter state 0x62) hands over too. Coconut hits still fail.
- **Sunny Beach, Turtle Soup I and II:** the hand-over carries the spawn cursor
  and timers. Exit strips use chef AI +0x64 and +0x98 and set moby +0x49 = 2.
  The next chef update cancels the round (state 0xA). Entry strip centre
  88248,39414,27136, pot 92764,37233,27136. Turtle states: 0 walk, 2/4 pushed,
  11 recover, 12 jump into the pot, 15 wait at the pot, 3/13 safe. Finishing
  after a disconnect was not shown, only the takeover.
- **Fracture Hills, Alchemist** (moby 46): AI +0x24 path (+2 point, +0xA
  direction), +0x2C actor used for the checkpoint, +0x30 attacker, +5 accepted.
  State 3 walks. +0x49: 3 accepted, 0xC8 lost. Only state 3 is handed over.
- **Fracture Hills, Hunter** (moby 45): AI +0x38 path, +0x58 target, +0x60
  limit, +0x64 cursor, +0x5C checkpoint actor. States 2 walk, 3 shoot, 1/0x64
  wait for the target, 1/0xCA path end, 0x63 missed bash. The accept functions
  are 0x8007A294 and 0x80078AE0. The heir saves the same checkpoint values,
  so a later defeat offers a native retry.
- **Fracture Hills, Earthshapers** (mobys 38 to 44): state 0 can resume
  anywhere. States 9 and 0xA are stunned, timer AI +0x1C = 0xA0, restarted on a
  hand-over. The seven stand up to 38000 units apart, so "near" for the bashes
  means 16000 units from Hunter or from any still standing.
- The previous leader's checkpoint still holds the accepted round. Its retry
  dialogue opens on the first update after the load, before the mod ticks, so
  the talk check blocks it while a partner leads.
- Fracture runs that passed: escort with host or guest starter dying, defeat
  after the takeover, guest leaving mid-walk; bashes with the same three starts,
  one missed bash after the takeover, partner far away, solo, and the finisher
  regressions (split hits both ways, finisher dying).

## Shady Oasis (level 42) audit, 2026-12-23

Level index 16, NTSC-U, 205 fixed mobys at 0x801669A8 (217 after setup). Update
0x8006F9A8, spawn 0x80082EB0. Addresses come from the disassembly; **Seen** marks
what also ran. The mod had no code for this level at audit time.

- Totals: 400 gems (0x8006AC44), two orbs (0x80069FE0, mask 3), talisman
  0x8006B274. Flags 0x80067148: bit 0 lamps, bit 1 Grundy round 1, bit 2 round 2.
- Berry hippo 1 (0x189, 0x8007E3E0). AI +0x5C points to the path at 0x8016DE78
  (151 nodes, cursor at +2). The cursor is outside the streamed AI block, so each
  client walks its own. AI +0x38 is the current wall, +0x3C the target berry. Stops
  at nodes 31, 59 and 132; node 150 gives the talisman. **Seen** 0 to 59 and, with
  the cursor injected at 130, 132 to 150
- Bushes 0, 2, 122, 123 (0x186, 0x8007C718) spawn berries (dynamic 0x187). The AI
  of bush 0 holds the berry count (+4) and list head (+8, a local pointer). Walls
  8 to 11 (0x20D) and 32 (0x20E).
- Rock throwers 7, 24, 25, 148, 153 (0x14C, 0x8007B328). AI +0x14 points to the
  held rock (dynamic 0x182); the throw writes 0x3C to rock +0x48. **Seen**
- Lamp owner 12 (0x188, AI+0 = 1, 0x8007CDFC). States 0x33/0x34 present the
  thieves with a lock and camera 9 for about 200 ticks. At count 3 (0x80066FEC)
  they set flag bit 0, zap the local Spyro and give the orb. Thieves 13, 34, 35
  (0x108, 0x80079E14) add to the count at the end of state 0x35, only on the
  client that runs that death (0x8007AFA4). **Seen**
- Grundy 31 (0x188, AI+0 = 4). AI +0x3E stage, +0x3F active, +0x46 spawned, +0x47
  freed, +0x48 failed. Bashes 0x80067084, goal 0x80067088. The brothers are
  dynamic 0x21E (0x80082748). The win zaps the local Spyro. Needs headbash and
  powerup gate 30 (0x1CF, 11 spirits). **Seen** for the round of 8
- The 15-cousin round is in the code and dialogue (bit 2), but no run opened it:
  after the first orb AI+5 stayed 0xFF and Grundy refused to talk, solo too. The
  level has only two orbs. Its native trigger is unresolved.

Confirmed failures (two isolated clients; positions, damage, Triangle, spirits and
headbash injected; native scripts ran the rest):

1. The partner's game can freeze. With the host leading the hippo past thrower 25
   and the guest at the entrance, the guest looped in MobyUpdateSector
   (0x80041634), 2 runs of 2. The streamed AI +0x14 names a rock slot already free
   on the guest; the throw writes 0x3C there and revives it out of its list.
2. Split thieves lose the orb. Host killed 13 and 35, guest 34: counts 2 and 1,
   all thieves gone on both, no orb.
3. A death also loses it. The host killed 13 and died: count 0, thief 13 removed
   again by the partner's summary. After 34 and 35 the count was 2. After another
   death all three were removed and the count was 0.
4. The streamed thief presentation locks a guest at the entrance (camera 9, lock
   0x10000002, T258 to T454).
5. A distant guest who got the lamp orb still has count 0 and flag 0. Talking to
   the lamp owner gave the first invitation and started the presentation again.
6. A partner beside Grundy gets a private round: own brothers and count, 4 and 8.
   The host failed three times while the guest won alone.
7. If Grundy's starter dies, the partner's stage keeps running. A partner who came
   later had count 6 and goal 0 when the run ended. No award was seen.
8. The hippo can split. A late joiner had it at node 0 while the host was at 31.
   A guest standing by the first bush also kept it idle at node 0.

Suspicion: bush 0's count reached -1 once with the partner nearer to it, so a berry
might be lost.

Passed: solo lamps, Grundy's 8 and hippo to node 31; hippo hand-over at node 31 with
the partner at the entrance; talisman and portal for a distant guest; Grundy's orb
for a distant guest without a teleport, and his failures not moving them.

Orb rules: apply both (reward scene to the finisher, progress outlives the starter)
to the lamps and to Grundy's brothers. The hippo needs only shared progress.

Not tested: gems, real flames and charge, supercharge routes, unaided route from
node 59 to 130, late join after killing thieves, disconnects, three players,
re-entry, visuals.

### Shady Oasis fixes, 2026-12-23

`levels/shady.c`. The eight failures above no longer happen in the runs below.

- Bruno, Grundy, the hippo, bushes, walls and pillars run locally. The room message
  carries the thieves hit, the walls broken, the round's saved brothers, the
  hippo's pose and cursor, and the berries on the ground.
- Throwers are still streamed, but only the first 0x14 AI bytes, so the held rock
  at +0x14 stays local. A rock left behind by a skipped release gets state 0x3D.
- The count at 0x80066FEC is derived from the removed thieves. Whoever is not the
  finisher keeps Bruno's timer (AI +0x64) at 0xB4, so the zap never starts there.
- Grundy: a partner within 16000 units runs a copy of the round. Only the leader's
  brothers can sink. AI +0x47 stays one short of the goal except for the finisher.
- One client leads the hippo, the others show it with state 0x70. It passes to a
  much closer player while it waits, or to whoever is left after a death or a
  disconnect. Of two claims, the higher cursor wins, then the lower slot. Copied
  berries sit in state 0x34, which the local hippo ignores.
- Passed: split thieves, death after the first kill, two last hits crossing, death
  after the last hit, late join, partner at the entrance past thrower 25, brothers
  bashed by both, starter dying, walking away or disconnecting, a sunk brother with
  the partner beside, either player feeding, hippo leader dying or disconnecting,
  talisman for both, talking to Bruno afterwards, solo runs. No hang.
- Not verified: rendering, the route from node 59 to 130 unaided, three players,
  real flames and headbashes, supercharge routes.
- The owner confirmed that Grundy has a single round. The script has code for a
  second one (goal 15), but it is not part of the level's objectives.
- Owner playtest, 2026-12-23: everything fine except the "?" jar, whose camera
  played for both. Fixed, **Seen** with injected hits by host and guest in the three
  levels: one scene per jump, only for the hitter.

## Winter Tundra (level 50, index 21): orb rock, 2026-12-23

- Rock: fixed moby 20, type 682 (0x2AA). Update at 0x8007877C (shared with type
  680). Damage 0x80000 at +0x18 with the local Spyro within 1600 units calls the
  level spawn function `[0x800670B4](113, rock)` at 0x80078AE4, then sets orb AI
  halfword +0x12 = 2, orb byte +0x54 = 2 and adds 300 to its Z. It then throws
  type 681 debris and calls Despawn (0x80079A24). From the recompiled overlay.
- Orb: type 113 (0x71), +0x3A = 20. AI +0x12 is the orb number, so this one is bit
  2 (mask 4). State 0 waits, state 1 is the pickup. The update at 0x80071DBC only
  removes an already owned orb when +0x3A is 0xFF, never one from the rock.
- Breaking the rock does not set its collected bit, so an untaken orb's rock
  returns on a reload. Taking the orb sets it. **Seen** in both cases.
- Bug (**Seen** in the owner's two games and reproduced): the replicated despawn
  removed the rock and set its collected bit without spawning the orb. Only the
  player who broke it had an orb, whether host or guest.
- Fix: `despawn_local` spawns the orb with the rock, and leaves the bit clear until
  the orb is taken. `merge_orbs` removes the partner's copy and sets the bit.
- Verified in isolated pairs: host breaks and guest takes, the reverse, both
  breaking within the delay, guest dying before taking it (orb returns), late join,
  and both dying (rock returns). Mask 4 and total 1 on both each time an orb was
  taken. Damage, deaths and positions were injected. Not tested: both taking it
  in the same instant, a real headbash and how it looks on screen. The partner
  does not see the debris.

## Mystic Marsh (level 51, index 22) audit, 2026-12-23

NTSC-U, 238 fixed mobys at 0x80192324 (247 after setup). Update 0x80071238.
Addresses come from the disassembly; **Seen** marks what also ran in isolated
pairs with injected position, damage and Triangle.

- Orbs 0x80069FE6 (mask 7): bit 0 fountain, bit 1 thieves, bit 2 pencil. Talisman
  0x8006B27A. Flags 0x80067148 use the same bits, and only the client that runs
  the award sets them. **Seen**
- Basil 40 (0x1FE, 0x8007FB60). Talking sets 0x8006ABF8 = 1. At 0x80066FEC = 4 he
  sets flag bit 1, AI +5 = 2, zaps the local Spyro and gives the orb. **Seen**
- Thieves 29, 39, 43, 49 (0x1A, 0x8007B01C), states 7, 8, 9 while dying. The last
  one spawns a spark plug (dynamic 0x273, 0x80080B34) that takes the local Spyro
  as target: camera mode 0xC for about 90 ticks, then count++. **Seen**
- Professor 63 (0x25C, 0x800801D8). Items 55 to 59 and 61 (0x15, 0x8007A4A0), kind
  at moby +0x3C, 5 = pencil. States: 0 idle, 1 carried (copies the local Spyro's
  position, hidden), 2 spat, 3 flying, 4 hidden, 5 taken, 6 tossed. A pencil in
  state 0 within 0x1000 units sets flag bit 2 and gives the orb. **Seen**
- Trades: 50 takes 55, bird 62 drops 56, 51 gives 57, 52 gives 58, 54 gives 59, 60
  gives 61. **Seen** up to 54.
- Snoozle 37 (0x1FB) sets flag bit 0. Jets 220 to 227 (0x420, 0x8008159C) run only
  with flag bit 0 or 0x80066F44 = 1.

Failures before the fix, each **Seen**:
- Thieves: every death plays the spark plug camera on a partner at the entrance. On
  the fourth plug that partner is also locked, zapped to Basil and put in his
  dialogue. In one run Basil's streamed AI +5 = 2 arrived first and avoided it.
- Thieves: the starter died with one kill each. The reload zeroed their counter and
  the partner's removals came back without counting. With the partner gone, the
  last two kills left the count at 3 of 4 and no thieves. No orb until re-entry.
- Items: picking one up streams state 1, so the partner's copy sticks to the
  partner, hidden. After the carrier drops it, the copies differ (120572,62108 and
  110592,36536) and the partner's stays in state 1.
- Trade scenes lock a distant partner for about 40 ticks (trader 51).
- Pencil: two players beside the professor both get the zap and the dialogue. A
  distant partner only receives the orb.
- The partner's fountain flag stays 0 after the orb, so by the code their jets
  stay off. Not seen on screen.

Fixed in `levels/marsh.c`, 2026-12-23. The nine failing cases of both levels were
rerun in isolated pairs and passed. Position, damage, Triangle and some item states
were injected, and the scenes ran natively:
- Basil, the professor, the traders and the items run locally. A room message carries
  the accepted hunt, the thieves caught, who holds each item and each trade's phase.
- A thief that has a hit pending or was caught takes no snapshots. Each client counts
  the caught ones. The spark plug and Basil's scene go to the last hitter.
- Trades run for whoever delivers the item. The others see a copy (state 0x70), then
  the finished trader and the next item. A death or exit mid-trade completes it.
- An item whose holder dies or leaves returns to its place, where it can be picked up.
- **Seen**: starter dead with the partner finishing or leaving, holder dead or gone,
  pencil with both beside him, finisher dead before the thanks, late join mid-chain.
- Not checked on screen: the held item copy, the jets, trader animations.

## Cloud Temples (level 52, index 23) audit, 2026-12-23

NTSC-U, 206 fixed mobys at 0x8018B110 (212 after setup). Update 0x8006E8A8. Same
method and marks as Mystic Marsh.

- Orbs 0x80069FE7: flag bit 0 Agent Zero, bit 1 bells, bit 2 last wizard. Talisman
  0x8006B27B.
- Wizards (0x1C7, 0x8007797C): 1, 35, 36, 38 and 56 (last). AI +0x30 wand (0x1C8:
  33, 34, 37, 39, 55), +0x34 done, +0x3C wall (0x1E: 51, 52, 53), +0x40 player path.
  Warlocks 0, 7, 8, 16, 54 (0x1C9, 0x80079164) drop the wands. When the wand leaves
  state 0 the script zaps and locks the local Spyro (0x10000002) with camera 9,
  about 360 ticks for 35. **Seen** for 35 and 56
- Bells 23, 25, 27 (0x14F, 0x80073E98): charge damage 0x20000, state 1, 0x80066FEC++
  and Murgen 32's byte +0x49++. Murgen 3 gives the "one bell left" scene, 5 sets
  flag bit 1 and the orb. The reward reads +0x49, not the counter. **Seen**
- Trolls (0x1EE, 0x800750AC): superfreeze damage 0x1000000 gives state 4 and puts a
  local pointer to spawned ice (dynamic 0x271) in AI +0. Thaw after 500 ticks.
  AI +0x28 must be nonzero first. **Seen**
- Agent Zero 22 (0x1E7, 0x8007A8D4): AI +2 accepted, +0x28 path (cursor at +2), +0x44
  hide region, +0x60 hideout. States 2, 3, 6, 7 walk, 0xC caught, 0x1E zap, 0x1F
  reset, 0x28 reward. All tests read the local Spyro. **Seen** except the hideout

Failures before the fix, each **Seen**:
- Wizard 35: a partner at the entrance runs the whole scene. The script walked them
  off the edge from 16241,16507,16744 to 13145,13550,11644 and they died. Both
  directions (host or guest killing the warlock). The wall opens on both.
- Wizard 56: a distant partner is locked and zapped to 79490,75552.
- Agent Zero: when the player is caught, a distant partner is locked and zapped to
  86016,56796, beside his start.
- Bells split two and one: if the first player stays closer to Murgen, their
  snapshot (0/4) overwrites the finisher's stage 6 after about 5 ticks. The
  finisher is zapped without scene or orb. Talking to Murgen then gives it. With
  the other player far away it works. The counter reads 1 on the finisher.
- Trolls: with a partner closer to the troll, the freeze is undone in 1 or 2 ticks.
  With the partner far, their copy holds a pointer to a free slot. It thawed once
  without a freeze or crash.

Works: late join after a wizard scene, a partner beside wizard 35, one player
ringing all three bells, and a death after the first bell. The bell counter shows
one too many after a death in a solo run too.

Fixed in `levels/cloud.c`, 2026-12-23, same method:
- Native wizard scene: it starts in state 0 when the moby at AI +0x30 (wand, -1 =
  none) has a state other than 0. The warlock sets it from AI +0x18 only on the
  hitter's client. AI +0x34 = done, +0x38 = destination, +0x3C = wall. The mod
  withholds the wand link in company, so only the hitter runs the scene.
- The others see the wizard as a copy (state 0x70). When the scene ends, the hitter
  dies or they leave, everyone gets the wall broken and the wizard in state 4.
  The wall needs draw radius (+0x4A) 0xFF to break offscreen.
- 0x800392A8(group, state) writes +0x48 of every moby in a group (table at
  0x800670E0, halfword indices, bit 15 ends). It is not a terrain animation. Group 0
  holds the steps 11 to 15 (0x76, 0x800769A8): 1 flies, 2 and 3 set them down in 60
  ticks, 4 rests. Wizard 1 sets them to 2. Group 1 holds the trolls 29 and 79, in
  state 3 until Murgen talks (0x80078508).
- Owner playtest failure, fixed: after the first wizard both games kept the steps
  flying. Each client's snapshots, still in state 1, undid the other's state 2. Read
  from the owner's live RAM: wizard done, all five steps in state 1 on both. They are
  now local and set down wherever wizard 1 is done. The trolls' release is shared as
  a fact. **Seen** with host and guest hitting, and a late join.
- Warlock fireballs (0x20F, 0x8007C5B4) are dynamic. A warlock in state 3 throws one at
  0x80079658 through the level's spawn function 0x8007EB90 (overlay 28), AI +0x11 balls
  left, AI +0x12 cooldown. Ball AI: +0 aims at the local Spyro, +2 life, +4 height, +8
  thrower, +0xC trail from 0x800502FC. State 1 bursts. Even without aiming it drifts
  20 units a tick towards the local Spyro's height.
- Found while chasing the beast report below: every client threw its own ball at its own Spyro. Now
  only the player closest to the warlock spawns it. The others show a copy that does
  not aim but still burns. A copy that burns its player ends the original. **Seen**
  with both roles as target and both stepping in front, one health lost each time.
- Horned purple beasts (0x1EB, 0x8007BA14; actors 3, 5, 9, 43, 44, 46, 202) are a
  different enemy from the warlocks (0x1C9). State 1 waits on AI +0x10 (0x8007BF10), 3
  winds up, 4 throws a 0xAB at 0x8007C098, 6 dies and drops another 0xAB. Ball AI: +0
  velocity, +6 life, +0xC ticks until it hits actors, +0xF hurts. State 3 flies, 4 bursts.
- The owner's report was about these beasts. The first fix only covered the warlocks,
  found from the owner's live RAM. Both now share the same code. The native update also
  turns the thrower to the local Spyro and starts attacks on it, so everyone but the
  closest player holds the streamed yaw at +0x46 and the cooldown. **Seen** on beasts 5
  and 202 and warlock 7, both roles as target, and a partner stepping in front.
- A beast dies in state 6 for about 53 ticks before it is removed. If the partner was
  the closest player, their live copy undid that death on the attacker. Owner playtest
  failure, reproduced with real fire on 202: the hit read 0x10000, state 6 lasted a few
  ticks and went back. Snapshots now stop while a hit or state 6 is on, and the
  attacker announces the death. **Seen** with real fire on 202, 5 and warlock 7, either
  player attacking with the other closer, and both attacking 202.
- The owner still could not kill beasts as the guest after that fix. Their live guest had
  beast 5 in bucket 0x103 at a position in cell 0xE3, the host had 0xE3. A copy that
  gets its position by network and stands still never runs the native relink, so fire
  misses it. `relink_bucket` now runs after every applied snapshot, in all levels.
  **Seen**: a guest arriving after the beast walked reproduced 0x103 against 0xE3 and
  its real fire missed. With the fix it hit, and beast 5 died on both. Roles swapped too.
- Spyro's real yaw is the 12-bit word at +0x6C. A test that only writes the byte +0x0E
  breathes fire the wrong way.
- 0x8001F618(from, to, 1) returns 1 for a clear line and 0 for a blocked one. It also
  tests actors, the caller included: 0x8007B444 clears moby +8 first. The mod did not,
  and read the answer backwards, so Zero saw everyone in his cone through walls (owner
  playtest failure at 83335,58287,20072). **Seen** after the fix from his desk: hidden
  there and at 86660,54000, in sight at 85351,57582 and 81838,56914. In pairs, the old
  build caught a hidden host at 86660,51866 one tick after setting off. The new one did
  not, and set off about 2 s after a caught player hid. A player in plain sight at
  98304,60416 is still caught. The middle of the hide region is not hidden: he sees it
  when he looks back, and that catch is native.
- Agent Zero runs natively for whoever starts the walk. The others see a copy (state
  0x70) that runs the native catch test against their own Spyro, up to 12000 units.
  Whoever is caught gets state 0xC with AI +2 = 3, so the zap and "I saw you" are
  theirs. The leader's walk ends and he goes home, without a scene. A second client
  can lead next.
- The walk changes hands. A follower less than half as far from him as the leader,
  with the leader over 4000 units away, copies AI +0x2C to +0x37, the path cursor and
  the state, and runs him from there. The same happens when the leader dies or leaves
  with a follower within 24000 units. With no follower the walk restarts.
- Native walk: states 2 and 3 walk, 0x14 and 0x15 stop, 0x16 looks back. He catches
  anyone who touches or damages him. While he walks or looks back, a heading within
  0x1C and a clear line (0x8001F618 from 900 above him, 1 = clear) also count, at
  any distance. State 0 at the last waypoint = arrived. Entering the region at AI
  +0x60 then gives state 0x28 and flag bit 0. The orb comes from talking to him.
- He sets off (0x8007AAF8) when the local Spyro is in the region at AI +0x44, its
  height at +0x4C, out of his sight (0x8001F618), with AI +2 not 0. So a caught
  partner did not hold him back if the starter was already hidden. The mod raises
  +0x4C by 0x10000000 on everyone else until the caught player is out of his sight,
  over 12000 units away, dead or gone, or 600 ticks (20 s) after that dialogue.
  **Seen** with both roles caught, a timeout, a death and an exit.
- Doors 40, 41 and 42 (0x1F) open for him by AI +0x37, state 1 and then 2. A timer at
  the door's AI +0x18 starts at 0x78. Crossing the thin region behind the door clears
  it (0x80076530). If it runs out the door closes (state 3) and sets his byte +0x49
  = 1 (0x80076404), and then he zaps the local Spyro with AI +2 = 4, "I lost you".
  Only the local Spyro counts, even when the door is far away. The mod shares each
  crossing and clears +0x49 on everyone but the leader. Doors open from the inside,
  so nobody is trapped when the walk ends.
- Owner playtest failure, fixed: the host started, the guest followed, the guest's
  door stayed shut and the host got "I lost you". **Seen** fixed with both roles: the
  follower crosses, finishes and gets the orb while the starter stays, dies or leaves.
- Inline animation starts set moby +0x40 to 0 for one-frame animations and 0x30 for
  the rest. The opposite value freezes the animation and its door.
- Arrival is shared and survives a death. The first one into the hideout gets the
  dialogue, and everyone gets the orb. **Seen** with host and guest as the intruder,
  both arriving at once, late join mid-walk, leader dead or gone. The last stretch
  was shortened by moving him to the third door. Not checked on screen.
- Bells and Murgen are local. The room keeps the set of rung bells and derives the
  counter and +0x49 from it. The scene goes to whoever rings the last one.
- Actors 28 (0x150) and 29 (troll) share AI block 0x80193728, 65 (0x25B) and 66
  (troll) share 0x80194698. 28 and 65 are markers with no storage of their own. Their
  snapshots zeroed troll AI +0, the link to its ice, and the cube stayed for ever with
  no owner. It needs a partner within 16000 of the marker. They now send no AI bytes.
  **Seen** in the owner's RAM and on the old build, gone on the new one.
- An unfrozen troll never clears flame damage (+0x18 = 0x10000). The mod read it as a
  pending hit and stopped syncing that troll. Only 0x1000000 counts now. **Seen**
- A troll copy found at z 0 on one client never recovered: that client judged itself
  closest by the wrong position, and was too far from it to send. A copy out of
  sending range now yields. What first dropped troll 63 is not known. **Seen**
- Frozen trolls take no snapshots. Freeze, thaw and smash are shared as events and
  each client spawns its own ice.
- **Seen**: both hitting the warlock at once, host or guest hitting, the hitter dead or
  gone mid-scene, late join mid-scene, last two bells at once, ringer leaving.
- Not checked on screen: the wizard copy, the bell swing on the partner, the ice.

## Robotica Farms (level 61, index 25) audit, 2026-12-25

NTSC-U, 248 fixed mobys at 0x80183224 (270 after setup). Update 0x800700B0, spawn 0x8007DC98.
Addresses come from the disassembly. **Seen** marks what also ran in isolated pairs, with
positions, damage and Triangle injected. The fixes are in `levels/robotica.c`.

- Orbs 0x80069FE9 (mask 7), 400 gems, no talisman. Flags 0x80067148 use the same bits: bit 0
  bug light, bit 1 tractor path, bit 2 crow bugs. **Seen**
- Farmers are type 0x10D (0x80079FB0), kind at AI +0: 47 greeting (1), 48 Applebee (2), 49
  Barleycorn (3), 50 John (4).
- Crow bugs 4 to 7 (0x17A, 0x8007B908): 5 hit, 0x61 leaves, 0x63 dead. The hit adds 1 to
  0x80066FEC. In 0x63 the timer at AI +0x34 (0x708, 2 per tick) brings the bug back after about
  900 ticks and takes 1 off. All four have to be down within that time. **Seen** Applebee sets flag bit 2 and zaps the local Spyro when all four are in 0x63 at once
  (0x8007A038). The counter does not decide. **Seen**
- Tractor path: eight obstacles, 52 and 59 (0x282, damage 0x400000), 61 and 210 to 214 (0x281,
  damage 0x40000). Each adds 1 to the word at 0x8018C57C, which is AI +4 of obstacle 52.
  Barleycorn needs exactly 8 there (0x8007A228), then writes 9 and zaps. **Seen**
- Talking to Barleycorn turns on whirlwinds 36 and 37 (0x400, state 0 to 1). **Seen**
- John sets flag bit 0, runs a camera scene and starts terrain animations 2, 10 and 11. None of
  the three is in collision list 6. **Seen**
- Bomb dispensers 9, 12, 15, 16, 21, 25 (0x25A, 0x8007CCAC): AI +0 points to the bomb they
  spawned (0x256). Their robots (0x174) write state 2 through that pointer (0x8007A7D8). Seed
  dispensers 0x279 keep the same kind of pointer at AI +4 to a 0x27A.
- Dragonflies 10, 13, 18, 19, 24, 40, 41, 44, 51 (0x175, 0x8007A8DC) spawn a shot of their own
  type, state 8, at 0x8007B38C, aimed at the local Spyro.
- 202 is the jumping jar (0xCE), 201 a rocket (0xCC) for chest 193 (0xCB), 32 to 35 tilting
  platforms (0x25D), 28 to 31 windmills (0x269).
- 243 and 244 (0x283) share the AI block of seed dispenser 245. Effect not tested.

Failures before the fixes, each **Seen**:
- Tractor path split between two players: all eight are gone on both clients and nobody gets the
  scene or the orb. Ended 4 and 4, 7 and 5. Same if the starter dies after four (finisher at 4)
  and with a late joiner (4 and 4). A removal by network only counts when the snapshot happens to
  carry the damage word, so in one run it did reach 8. Leaving the level puts the obstacles back.
- Crow bugs split two and two: each client keeps the partner's two alive. No reward until one
  player kills all four. Same if the starter dies after two, and with three and one.
- Finisher's scene: with a partner closer to the farmer, the finisher is zapped but the dialogue
  does not open and there is no orb. Talking with Triangle afterwards gives it. Both farmers.
- Whirlwind 37 was on for whoever talked and off for a partner out of sending range (16000). When
  that partner came closer, their copy turned it off for the first player too.
- Dragonflies: each client throws its own shot at its own Spyro.
- Jar 202: a partner at the entrance is locked for about 86 ticks on each of the four hits.
- Bombs: with two players near dispenser 9, one client spawned the bomb and the other only got
  the pointer, to a slot where it has no such bomb. The cycle stalled on both in one of two runs.
- Platform 32: with a partner standing at its centre, the other player's copy snaps back about
  every 6 seconds (Spyro's height 8135 to 8452). Steady alone and with the partner far away.
- Late join after the bug light: the orb arrives, animations 2, 10 and 11 stay stopped.

Worked already: one player finishing any of the three with the partner at the entrance (that partner gets
the orb and is not moved), John's scene, the rocket and its gems on both clients.

Fixed on 2026-12-25, each rerun in isolated pairs:
- 0x8003A0D8 gives the orb line when a flag bit is set in 0x80067148 and clear in 0x80066FF0.
  Setting the flag with farmer AI +5 = 0 leaves the orb for whoever talks to him. After the
  thanks AI +2 is 2 for Applebee and Barleycorn, and AI +5 is 0xFF for all three. **Seen**
- Obstacles and crow bugs are shared as sets. The barley counter is written from the set on every
  tick, and stays at 7 for whoever did not end it. Applebee's list (AI +0x30) points at himself
  meanwhile. Checked: 2+2, 3+1, 4+4, 7+1, partner closer, starter dead, starter gone, both dead,
  late join, partner disconnected, last two hits at once, finisher dead before the thanks. **Seen**
- Crow bugs return at the same time on both clients, as late as in single player. **Seen**
- Whirlwinds on for both from the first conversation. Jar 202 no longer locks the partner. Bees
  0x175 throw one shared shot (spawn call at 0x8007B340, overlay id 30). **Seen**
- Each client runs its own dispensers, bombs and seeds. A robot's fall is shared. The dispenser
  keeps its cycle of 81 ticks on both clients, but the bombs of each one are out of phase. **Seen**
- Seesaws 32 to 35 (0x25D, update 0x8007CF1C): AI +0 is the turning speed and AI +4 the angle, 24
  bits, from -0xC0000 to 0xC0000. Each tick adds ((platform - Spyro) . facing) >> 12 to the speed
  while g_Spyro +0x144 is that moby, or 0x40 while he is not on it. Every client now runs its own
  and adds the weight of the other riders. The first slot on it corrects the angle of the rest.
  Checked with opposite ends, unequal distances, same side, an onlooker and one getting off:
  same angle on both clients once it settles. **Seen**
- Bombs 0x256 (0x8007C3C0): state 0 or 1 waits on the dispenser, 2 and 3 roll, 4 was charged, 0x62
  explodes. Damage 0x20000 charges it: speed at AI +0 and +4 from Spyro's yaw, AI +0x10 = 0xB4.
  AI +0x14 is its dispenser, whose AI +0 points back until the bomb rolls or explodes. The mod
  announces 0xB4 with place and speed, and the others launch theirs. The bomb left by a fallen
  robot is shared: if one client has it, all get it, until someone uses it. Checked with each
  client charging, both at once, a rolling bomb, robot alive, and only one client with a bomb
  left. The damage was injected. **Seen**
- Late join after the bug light: animations 2, 10 and 11 run. **Seen**

Not tested: real supercharge, seeds in use and headbash, windmills, the look of any scene.

## Enemies that shoot, 2026-12-24

NTSC-U. Each address is the call through the spawn pointer 0x800670B4 in the level's moby
update, from the disassembly. **Seen** means the shot also ran in isolated pairs, where each
client spawned its own copy. Results per enemy are in `mods/spyro-mp/ENEMY_PROJECTILES.md`.

- Aquaria Towers (22): 0xA3 spawns 0x11F at 0x8007A3E4 (local Spyro) and 0x80079B3C (another
  actor). **Seen**
- Sunny Beach (23): 0xAF spawns 0x11F at 0x80078644 (local Spyro) and 0x80078374 (another
  actor). **Seen**
- Skelos Badlands (31): 0x26 spawns 0x27 at 0x800774D0 (local Spyro) and 0x80076F4C (another
  actor). **Seen**
- Crystal Glacier (32): 0x4F spawns 0x9D at 0x800782E4 (probably local Spyro), 0x80077D50 and
  0x80078640 (other actors). **Seen**
- Zephyr (34): 0xBF and 0xC0 spawn 0xC1, and 0xC7 spawns 0x14D along its facing. **Seen**
- Scorch (41): 0x1DC spawns 0x1C5 at 0x8007B9C0 and 0x8007BF4C. Monkeys 0x1A8 throw a coconut
  of their own type at 0x8007ADDC, aimed at the local Spyro plus a lead from its velocity
  (+0xA0). With the monkey's +0x49 = 2 it goes to a linked actor instead. **Seen**
- Shady Oasis (42): 0x14C spawns rock 0x182 at 0x8007B6B0. The rock stays in the hand for
  about 30 ticks before it flies. **Seen**
- Magma Cone (43): 0x13E spawns 0x13F at 0x8007D120. The spawn (0x80080908) aims it. **Seen**
- Fracture Hills (44): 0x11 spawns 0x8 at 0x80072348 and 0x80072480. The target is at AI
  +0x1C. **Seen** 0x11 is a bee tree, its trunk is 0x69 (index at tree AI +4) and 0x8 is a bee.
  The trunk wakes it with Spyro within 0x1C00 (trunk AI +0xC, OctDistance) and 0x1000 in height
  (+0x10). Tree state 2 gathers the swarm, 3 attacks and 4 calls it back. It only goes from 2 to 3
  within 0xC00. Further out the bees come out and go home, also in single player. **Seen**
  State 3 copies the local Spyro to AI +0x1C on every tick.
- Fracture Hills (44): 0x60 is the plant that swallows Spyro (update 0x80072928). AI +0 is 1 in
  the ones that attack (3, 7, 11 among others) and 0 in the rest. AI +4 points to a word shared
  by the group with the moby whose turn it is to attack. States: 6 warns, 7 chases, 8 bites
  (+0x49 = 2 once it has someone), 4 and 5 hold, 10 spits, 9 goes back, 11 and 12 die. States 8,
  4, 5 and 10 write g_Spyro +0x20C, +0x21C, +0x22A and +0x24 without checking who is inside, so
  a streamed copy hid, moved and hurt a partner anywhere in the level. **Seen**
  `actors/plant.c` parks the copy in state | 0x40, which the update ignores. A flame does not
  touch the plant in 4 and 5. It does from 10 on. **Seen**
- Mystic Marsh (51): 0x1FC spawns 0x26F at 0x8007F110 and 0x8007F150. The spawn (0x80082A14)
  aims it. State 4 is the attack and needs the drawn flag +0x4D. The burst spawns up to four
  more 0x26F whose parent is the first. **Seen** with state 4 injected.
- 0x80041438 links a moby into its collision bucket. The level spawn functions already do it,
  and a second call makes an endless list that freezes the game. 0x80041538 relinks it
  safely. **Seen**: the freeze, in Zephyr.
- Overlay ids for `override_ovl`: Aquaria 10, Sunny Beach 11, Skelos 14, Crystal Glacier 16,
  Zephyr 18, Scorch 20, Shady Oasis 21, Magma 22, Fracture 23, Mystic Marsh 27, Cloud
  Temples 28, Robotica Farms 30. Id 15 is Autumn Plains (30). A wrong id disables the mod at boot. **Seen**
- Death states (+0x48): 0xA3 2, 0xAF 7 and 8, 0x26 5 and 6, 0x4F 2, 0xBF 6, 0xC7 3, 0x1DC 6,
  0x14C 3, 0x13E 2, 0x1FC 2. Zephyr's 0xC0 has 7 states, none of them checked as a death.
- Shady Oasis 0x14C keeps the rock at AI +0x14. State 0x36 throws it only if the local Spyro is
  within 0x1C00, in line of sight and with the camera facing it (0x8007B8FC). From the
  disassembly, and **seen** waiting for 600 ticks with the camera elsewhere.
  On release the ball goes 0x32, 0x3C, 0x46 in one tick, so 0x3C is never seen from outside.
  State 0x33 waits for ever if AI +0x14 is 0, which a snapshot can cause. **Seen**

## Portals, dialogs and drawing (December 25, 2026)

Decomp assembly plus paired sandbox runs (NTSC-U). "Pair" means the state was compared on host and guest.

- Portal records: pointer at 0x80066F00, count at 0x80066FA8, 0x44 bytes each. +0x18 centre (x, y, z), +0x40 draw
  distance of the scenery in 1024 units (0 = no scenery), +0x42 destination level. A portal is this record plus a moby.
- Return portal 0x1AA: state 0 waits for the talisman flag, 1 rises for 40 ticks, 2 is open. It writes the record's
  +0x40 = 0x10 itself when the local Spyro is within 0x1C00 and moby +0x49 is 0. Streaming its state left an empty
  frame. The mod keeps it local. Pair (Aquaria, talisman flag injected on the host): both copies played 0, 1, 2.
- Homeworld portal 0x40A: AI +0 destination, state 0 open, 1 closed. A linked NPC opens it: AI +0x40 portal moby,
  +0x4C record, +0x4E distance, +0x3C terrain animation, +4 = 1 once agreed. His script runs on one client or at load
  (tick 0x80067008 < 8). Ocean Speedway and Metro Speedway keep the flag in payment entries 31 and 32, with price 0.
  The mod sends the open records (message 'Q'). Pair: Summer Forest NPC 264 and Autumn Plains NPC 1 ran natively from
  their "after talk" state. Winter Tundra portal 5 was injected open, also with a late join.
- Yes/No menu: talk state 0x80016328. 0x8006713C = menu shown, 0x80066F08 = No selected, 0x80067134 = phase,
  0x80066F78 = the NPC's moby. Yes calls 0x8003A568, which takes the gems and sets AI +2, then StartDialog again for
  the reply. Refusing that call leaves a paid menu open. Reproduced in Glimmer (paid 1, menu 1), fixed in the same run.
- Mouth: 0x8006A138 object, 0x8006A15C state (1 and 2 bite, 3 carries, 4 spits). While carried, the Glimmer rock
  (0x23D) stays at its old position with draw distance (moby +0x4C) 0. Flight restores it to 0x50. Pair: the guest drew
  the flight.
- Game state 7, portal flight, by substep 0x800698F0: 0 leaves, 1 to 3 load, 4 arrives. Native entry is 0x80019928
  with a0 = portal index.
  Summer Forest to Glimmer, SPYRO_MP_CHAR_LOG with injected pad: state 7 can start with the previous jump or run
  action. Action 0x10 in mode 5 persists at (8192,8192,8192) for four ticks of state 3 before the spawn position
  takes over. The movement pass can skip this transition, so clear the last requested clip when flight starts.
- 0x80067E18 counts idle title ticks. At 900 the demo starts (seen with a build that does not reset it).
- DrawSpyro skips a Spyro more than 0x4000 away on any axis.

## Objects Spyro bites and spits, by level (2026-12-25)

A grabbable moby writes event 0x10000001 to 0x8006A1FC and its own address to 0x8006A208.
0x8006A138 is the held moby and 0x8006A15C the mouth state (1, 2 bite; 3 carries; 4 spits).
Event 0x10001000 is the powerup gate, not a bite. The levels were scanned statically for bite
requests (speedways excluded). "Seen" comes from isolated pairs, the biter against an onlooker.

| Level | Object | Between clients |
|---|---|---|
| Colossus, Hurricos, Zephyr, Mystic Marsh, Gulp | 0x153, 0x34, 0x12B, 0x15, 0x198 | Shared by their own modules. Not retested here. |
| Glimmer | 0x23D rock, spawned by the mole | One per client. Seen: the onlooker had no rock. Progress is shared. |
| Skelos Badlands | 0x3F (231 to 237, 246) | Seen: the initial ones are shared, the respawned ones are not. |
| Shady Oasis | 0x249 (208) | Seen: the initial one is shared, the respawned ones are not. |
| Cloud Temples | 0xAB dropped by a dead beast 0x1EB | Seen: not shared, and it lands in a different place. |
| Dragon Shores | 0x299, spawned by 0x29F | Seen: not shared. |
| Robotica Farms | 0x27A, spawned by dispensers 0x279 | Seen: not shared. |
| Magma Cone | 0x91 | Bitten and swallowed, never spat. Each client has its own. |

The scan found no bite request in the other levels. The effect of the hits was not tested.

**Fix (`actors/balls.c`).** The table above is the state before it. The six levels with per-client
balls (Glimmer, Skelos, Shady, Cloud Temples, Robotica, Dragon Shores) share one module with one row
per level. Dropper and ball: 0x242/0x23D, 0x45/0x3F, 0x40E/0x249, 0x1EB/0xAB, 0x279/0x27A, 0x29F/0x299.

- Ball states: 0 lies, 1 carried, 2 and 3 spat, 4 bursts, 5 shard, 6 falls. In 0x299, 4 is in the
  thrower's hand and 5 falls. Moby +0x3A is the dropper's index. AI +0, +4, +8 is the speed
  (0xAB: halfwords, 16 bytes describe the fall).
- Dispensers (0x45, 0x40E, 0x279): AI +0 list of places, +4 their ball, +8 wait for the next one.
  Robotica takes the places in turn. Skelos and Shady take the farthest from the local Spyro.
  Streaming their AI copied the pointer and made them drop extra balls.
- 0x29F in Dragon Shores: AI +0x44 its ball, +0 byte what it does. It throws after its dialogue
  (state 3 talks, 4 throws), so a streamed state cut the partner's dialogue and no ball came out.

## Metropolis (level 62, index 26) audit, 2026-12-26

NTSC-U, 198 fixed mobys at 0x8018DC8C (201 after setup: 198 Sparx, 199 the gate's 0x104, 200 the
first bomb). Update 0x80071A60, spawn 0x80081548, HUD 0x800717B8 and 0x80071838. Addresses come from
the disassembly. **Seen** marks what also ran in isolated runs, with positions, damage and Triangle
injected. The fixes are in `mods/spyro-mp/native/levels/metropolis.c` and listed at the end.

- Orbs 0x80069FEA (mask 0xF), 400 gems, no talisman. Flags 0x80067148 use the same bits: 1 first talk
  with the Inventor Droid, 2 three saucers, 4 five saucers, 8 ox. **Seen**
- Droids, handler 0x8007CA90, kind at AI +0: 22 greeting (0), 24 Logistics (1, ox), 29 Inventor (2),
  32 Maintenance (3, lifts). AI +0x30 gate index, +0x34 linked actor (24 to ox 28), +0x3C timer.
- Saucers 0x252 (0x8007D87C): 36, 44 and 45 first, then 19, 25, 31, 34 and 35 (parked in state
  0x10). 46 is only for the intro scene. Score 0x80066FEC, target 0x80067084 (3, then 5),
  0x80066F30 = 1 during a wave. The local kill adds 1. The Inventor awards when score equals target
  (0x8007CF1C). The next talk starts the second wave (0x8007D1B8). A checkpoint reload brings the
  saucers back with score 0, also in single player. **Seen**
- Ox 28 (0x253, 0x80079E64): HP 5 at AI +8, copied to 0x80067088. Damage 0x10100000 takes 1. AI +4
  is bomb dispenser 41 (0x28E, 0x8007B064), whose AI +0 points to the bomb (0x27F, 0x8007A1C0) it
  spawned. The Logistics Droid awards when flag 8 is clear and moby 28 is in a state >= 0x80, so
  each client awards on its own. **Seen**
- 47 (0x41A) sets camera 0x1B and 0x80066F30 = 2 while Spyro is on the ice.
- Lifts 37 to 39 (0x286) and 40 (0x287), 0x8007FAFC. State 1 (damage 0x80000) sets camera 0xE and
  writes the local Spyro without checking who rides. State 2 does not.
- Shooters: 0x291 (4, 5, 17, 21; shot 0x29E) and the saucers (shot 0x1BE, pointer at AI +0x3C) aim at
  the local Spyro. 0x24F (1, 2, 3, 6, 16, 20; shot 0x18F) fires along its own yaw. 0x254 (12) flies
  into the player. Both clients see it dive at the same place. **Seen** (42, 43)
- Gate 26 (0x1CC) gives superflame and flight for 0xE10. Its spirit count is at AI +0x64.

Failures found by the audit, before the fixes, each **Seen**:
- Freeze, reward scene: the finisher of a saucer wave hangs with the partner in view beside the
  Inventor (four cases, roles swapped, one run survived). The scene alone leaves about 8500 bytes of
  the primitive buffer. Drawing the partner overran it by 1564 (`OPENPETE_POLYBUF_GUARD=1`), then
  0x8001B2A8 writes wild.
- Freeze, ox: with one player at the ox and the other near the Logistics Droid, the distant one hangs
  (o3, o5 and o6, both roles; one repeat of o5 survived). It loops at 0x80041634, called from
  0x8007AAA0. Bomb slot 200 had been freed there (state 0xFE) and was live again in state 0, claiming
  bucket 0x1A5 without being linked. Likely cause: the streamed dispenser pointer.
- Freeze after the saucers: a player who was far away while the partner killed them hangs on
  reaching the Inventor (7 of 23 runs). The five whose logs were kept first logged a read of 0x0DC003E1
  from the draw pass near 0x80043920, about 17 s earlier, right after the kills. No kept log without that
  read hung this way. The actor with the bad model is not identified. The arrival was a teleport.
- Lift 37: a partner at the level entrance gets camera 14 and is dragged about 14600 units.
- Saucers split 2 and 1, or finished by the partner after the starter dies or leaves: all gone, no
  client reaches the target, no orb. A restarted player loses them again to the partner's summary.
  The second wave also splits (3 and 1 when the run ended).
- Ox: hits from the player farther from it are undone. Five hits with the partner closer left it
  alive. With both beside it, each client has its own bombs at other places and times.
- Ox award: the other client awards again. A player who comes near later, or joins late, is zapped
  to the droid from the ox area and gets the scene. With a partner beside the droid, the
  finisher is zapped but the partner gets the dialogue.
- After a partner's first wave the others have the orb but not flag 2. Three talks with the
  Inventor did not start the second wave. Whoever finished the first wave can start it.
- 0x29E and 0x1BE shots go to a different target on each client.

Worked: one player alone does all four orbs with the partner at the entrance, who gets each orb when the dialogue
closes and is not moved. The ox keeps its HP when the starter dies, and the other can finish it.

### Fixes and further native facts (2026-12-26)

- Droid AI: +2 is the dialogue line and +4 a flag that goes with it. Lines after each orb: 1 after the
  first talk, 5 after three saucers, 6 after five, 5 with +5 = 0xFF for the ox. They are shared
  after each conversation, with the flags at 0x80067148. The second wave can be started by anyone. **Seen**
- Saucer arena: centre 0x1A800, 0x18800, radius 0x6018, z from 0x7918. Whoever is inside takes part.
  The set of destroyed saucers is shared and the score is derived from it. It stays below the target until one
  finisher is chosen. **Seen**: split 2 and 1, both waves, starter dead or gone.
- Freeze, reward scene: the partners' models now go to a buffer of their own (guest_alloc, two halves)
  in `draw_others`, through the cursor 0x80067030 and end 0x80067034. This applies to every level.
- Freeze, ox: dispenser 41 and its bombs run locally. The number of each throw identifies a bomb, so
  one blown back (state 1) or blown up (states 2 and 3) does the same on the other client. A bomb is only tested
  against the local Spyro. The first player beside the ox leads the rhythm of its throws and
  keeps it when others come. A newcomer gets the bombs already rolling. **Seen**
- Freeze after the saucers: AI +0x3C points to the shot being held, a local dynamic moby. The streamed
  copy pointed at a freed slot. Saucer AI is now streamed up to 0x3C, and 0x291's up to 0x28.
- Droid 24's link at AI +0x34 is withheld from everyone but the finisher, so the ox awards once.
- Lifts: AI +0x17 is the floor. A trip moves the other clients' copies in state 2 (damage 0x100000).
  An empty lift comes down by itself in state 4. It waits while a partner stands on it, and
  a copy blocked by someone below makes the trip once it is free.
- On leaving, eight loads from 0x80044504 reach no device. Gulp and Scorch logs from before these
  changes show the same eight, so they do not come from this level.
- The score must stay below the target even for the tick in which a copy falls. Saucers 19 and 25
  update before the Inventor (29), who would award a second time.
- Rerun after the fixes, isolated and with injected positions and damage: ten repeats of the
  walk to the Inventor, both waves split, the starter dead, gone or cut off, the ox shared with
  deaths, late joins and a cut-off, and lift 37 with a partner below, above and far away. No freeze.
  Not tested: gate 26 and flight, lifts 38 to 40, re-entry, real fire, three players.
- Superflame shot 0x1E3 (0x80078CEC, shot in s4). Its damage calls return at 0x80078DC4, 0x80078F18,
  0x80078FBC, 0x800794D4 and 0x80079534. The copy of a partner's shot also killed the saucer on
  the starter's client, both claimed the last hit and the lowest slot won. Found by the owner. Copies
  no longer damage anything in any level. **Seen** with launched shots, both roles.
- The Inventor clears the wave of a Spyro outside the arena (distance call returning at 0x8007CBA0),
  so a last shot from there gave nobody the orb for 30 s. The finisher now passes that check. **Seen**

## Ripto's Arena (level 66, overlay 33): audit and fixes, 2026-12-26

Sources: NTSC-U overlay read from a RAM dump, solo runs and isolated host and guest pairs. Since the audit the
fight runs in `levels/ripto.c`: one client leads it, as in Gulp's Overlook. See "Fixes" below.

Native facts:

- Eight fixed mobys. 0 is Gulp (0x2B0, update 0x80077478), 1 the flying mount (0x2AD, 0x800759C8), 2 is Ripto
  (0x2AF, 0x8007EF20), 3 drops the orbs (0x2AC, 0x80075520), 5 is Elora (0x288). The spawn function is
  0x800881B0. State 0x63 hides an actor that is waiting for its phase.
- Ripto AI: +4 HP (s8, 60 at the start), +5 HP left before the next step, +6 phase, +8 set up, +0x2C to +0x38
  four links to local 0x262 actors that he shows before a shot, +0x44, +0x48 and +0x4C links to mobys 0, 1 and 3,
  +0x5C hits taken in a row, +0x6C sound handle.
- Phases: 0 to 2 on foot, 3 on Gulp (HP back to 80), 4 in the air (HP back to 80), 5 beaten. State 0x62 to 0x64
  is the change. State 0x64 adds one to the phase at 0x8007F338 and sets up the next one on each client.
- On foot and on Gulp only 0x140000 in moby +0x18 lowers HP (0x80080DAC, 0x800775F0). That is a power shot
  (0x100000) and the supercharge (0x40000). A normal flame or charge only knocks Ripto back. **Seen** with injected flags.
- Phase 4 gives the local Spyro flight (0x8006A1B8 = 1) and superflame (0x8006A1C8). Each hit takes 10.
- Orbs are 0x2B9, dynamic, and fall with a local random heading. AI +0x14 is the power. Three orbs give it.
  0x80067084 is the count of the local Spyro and 0x80067088 Ripto's. Spyro takes one within 0x3E8.
- Spyro's power also lives in Ripto's AI: +0x80 type, +0x8C orbs spent (3), +0x62 its timer. Ripto's own is
  +0x84, +0x88, +0x94 and +0x98. When +0x62 ends, 0x8007F7DC takes +0x8C from the local count. The timers of the
  powers are 0x8006A1C8 (type 0, shot 0x1E3), 0x8006A1D4 (type 1, shot 0x2C2) and 0x8006A1D8 (type 2, supercharge
  through 0x8006A1BC). Real hits set 0x100000 with either shot and 0x60000 with the supercharge. **Seen**
- Ripto stays idle until the local Spyro acts or hits him (AI +9). A test with still players never starts.
- The victory (0x8007F71C) sets the level flag and 0x800646AE = 1 and calls 0x80019230(15), which loads level 80.

More native facts, read from the overlay (static unless marked):

- Between phases 0, 1 and 2 only AI +6 changes (0x80080EA0). States 0x62, 0x63 and 0x64 are for 2 to 3, 3 to 4 and
  4 to 5. State 0x63 waits for Ripto's moby +0x49 = 1, which the scene director sets (type 0x424, update 0x80087764).
  Writing phase, state 0x63 and +0x49 = 1 skips the scene and the native code sets up the next part. **Seen**
- Ripto AI fields that only make sense on their own client: +0x18 to +0x3B, +0x44 to +0x4F, +0x5C, +0x62 (Spyro's
  power timer), +0x6A (trail ring index), +0x6C (sound), +0x80 and +0x8C (Spyro's power). All HP is in +4, also
  for hits on Gulp (0x80077854) and on the bird, whose hit counts at the end of its state 2.
- Gulp AI: +0x34 and +0x64 fixed pointers, +0x4C and +0x50 the two 0x2EA on his back, +0x54 sound, +0x88 the orb he
  is after, +0xA0 and +0xA4 texture handles (freed with 0x80050640).
- Bird AI: +4 and +0x38 point to its routes. The cursors live in the routes, not in the AI: s16 +2 in both and the
  direction in s16 +0xA of the first.
- Orb 0x2B9 AI: +0 velocity, +0xC ticks at rest, +0x10 pointer to Ripto, +0x14 power. State 3 rests. Moby +0x49 not 0
  means Ripto takes it. The dropper copes with a spawn that returns 0 and allows three at once.
- Shots 0x2B7 and 0x2EB (update 0x8007A634): s16 velocity x, y, z, and a sound handle in the high half of word 1.
  Spawns return at 0x80080888, 0x80082DD0 and 0x8007FD34. 0x2EB homes on the local Spyro.
- Gulp's rockets 0x2DA (0x8007DC1C, spawn returns at 0x800790A4) hang from him in states 0 and 1, fly in 2 and
  explode in 3. His wave 0x2E6 (0x8007E2C0, returns at 0x80079614) leaves 0x2E8 trails on its own.
- Spyro's shot 0x2C2 (0x8007B7D8): three words of velocity and a timer. State 0 flies, 1 and 2 explode.
- The spawner of ring 0x2C3 does not cope with a spawn that returns 0 (0x80080B40).

Fixes, all in `levels/ripto.c` unless noted (**Seen** in isolated pairs, both roles where it matters):

- Every actor of the level is local. The leader streams the four bodies and their AI without the fields above.
  The lead follows the player nearest to Ripto, goes to whoever lands a hit, and passes on after 45 frames of silence.
- A room of an earlier part of the fight is never followed, and a client that is behind skips to the current part.
  A late join in parts 2 and 3, and a partner who died in the air, catch up. The victory is kept.
- Each client plays the scenes between parts by itself, started by the leader's state 0x62.
- Orbs carry an id. Whoever takes one tells the others. Spyro's power and orb count are personal, Ripto's are shared.
- Shots 0x2B7, 0x2EB, 0x2DA and 0x2E6 are rows of `actors/shots.c`, thrown only by the leader.
- Shot 0x2C2 is shown to the others as a harmless copy, next to 0x1E3 in `world/player_shots.c`.
- The Despawn guard of Gulp's Overlook covers this level too.
- Verified: supercharge and 0x2C2 hits with the partner closer (HP equal down to the next part), twelve changes to the
  air without a freeze, five on foot, hits by both at once, the leader dying, leaving and losing the connection,
  three players, the ending with a partner dead shortly before, and a join after the victory.
- Not verified: real aim and harm in the air, visuals, high latency, Elora's entrance with two players.
- The run logs show "reached no device" while level 80 loads. The build without these fixes shows it too.

Failures of the generic stream before the fixes (**Seen**):

- Freeze, on foot. AI +0x2C to +0x38 are streamed, but the 0x262 actors only exist on the sender. Ripto despawns
  them and Despawn loops at 0x8004134C with RA = 0x80082E28. Three runs: host once, guest twice, one of them
  seconds after the start.
- Freeze, from Gulp to the air. The partner gets there a few ticks earlier and its despawn of Gulp (moby 0) is
  replicated. The local 0x8007F5E0 despawns him again and loops with RA = 0x8007F5E8. One of seven transitions.
- Reset. A client that loads the level brings a fresh Ripto, and the copy of the closest player wins. A late join
  in phase 3 took the host back to phase 0. A partner who died in phase 4 undid the victory of the other (state
  0x63, HP -6, back to phase 0 before the ending), who then fell and died. Both roles.
- Lost hits. With the partner closer, hits by the supercharge and by shot 0x2C2 are undone (60, 50, 60). A player
  can finish the phase alone, and the partner's copy then resets it. Shot 0x1E3 works in both roles, since
  `shot_damage` holds what it hits.
- Orbs are personal. One taken by a player stays for the other, and Ripto's count differs between clients.
- Spyro's power is streamed inside Ripto's AI. When one player's power ends, a partner with two orbs loses them.
- Shots 0x2B7 are personal. Two players 14000 units apart each saw them fly at themselves.

Working (**Seen**): the three phase changes, flight for both, and the ending with both alive (flag 0x800646AE = 1
and level 80 on both clients).

Injected: positions, HP before the last hit of each phase, most phase hits, power timers and falls. Real shots and
charges were only used on foot.
Eight test clients left the level (seven to level 50, one to the title) with no call from the script. It did not
happen again in the last fifteen pairs. Cause unknown.

## Dragon Shores (level 65, index 27) audit, 2026-12-26

NTSC-U. Provenance: level_65 overlay assembly, plus isolated solo and host/guest runs. "Seen" means observed in
those runs. The rest is static only. The failures below are from before the fix described at the end.

**Flags.** Everything the park remembers is in the payment table 0x80064670 ({s16 price, s16 paid}), with price 0:

| Entry | Paid halfword | Meaning |
|---|---|---|
| 15 | 0x800646AE | Ripto beaten. Winter Tundra opens the park portal from it at load. |
| 19 | 0x800646BE | Tunnel of love token (set at 0x8007D6F0) |
| 20 to 22 | 0x800646C2, C6, CA | Shooting gallery tokens |
| 23 to 25 | 0x800646CE, D2, D6 | Roller coaster tokens |
| 26 to 28 | 0x800646DA, DE, E2 | Dunk tank tokens |
| 34 | 0x800646FA | Entrance gate open |
| 35 | 0x800646FE | Theatre door open |

At load a set flag 34 or 35 opens the door and despawns its keeper (0x8007E678). `merge_payments` skipped
entries with price 0, so none of these reached the other clients (**Seen**). It now shares the ones above.

**Actors.** Spawn 0x8007F9D4, update 0x80070FF0, 118 fixed mobys. Type 0x29F (0x80079684) is every host, with
the role in AI byte 0: moby 2 gate (0), 92 theatre (1), 3 dunk tank (2), 12 tunnel (3), 9 gallery (4),
17 coaster (5). AI +0x50 is the terrain animation it opens and +0x54 marks the set-up as done. The gate needs
8000 gems and 55 orbs, the theatre ten tokens.

- Dunk tank: moby 4, type 0x296 (0x80078848), damage 0x900000, AI +0x20 round.
- Gallery: controller 10, type 0x41C (0x8007E688), states 1 set-up, 2 running, 7 fail, 8 win. Its targets
  (0x2A4, 0x2D0, 0x2BF) are local spawned actors listed from AI +0x3C. Score 0x80066FEC, goal 0x80067084.
- Coaster: cars 0 (0x293) and 22 (0x2CF), handler 0x80076F14, car +0x49: 0 waiting, 1 and 2 riding, 0x63 wreck.
  0x80077E14 writes the local Spyro without checking who is on board. Balloons 0x294, controller 18 (0x41F).
- Tunnel: boats 6, 13 and 14, type 0x298 (0x8007C330). AI +0x18, +0x1C and +0x20 point to passengers spawned
  locally. 0x8007C83C to 0x8007C870 despawns them. 0x8007C634 writes the local Spyro.
- 98 (0x422) opens the superflame door with 10000 gems and 64 orbs. Gate 99 (0x1CC) sets 0x800698BB.
- 103 (0x425) opens the theatre menu (pause page 0x80069914 = 2).

**Terrain animations** 2 (entrance gate) and 1 (theatre) are open at frame 0x3C. Playing one again closes it
(**Seen** for 2). At load the host sets frame 0x3B from its flag. Animation 3 is the superflame door.

**Failures (Seen in pairs, both roles unless noted):**

- Coaster: the car's streamed state pulls a bystander from the entrance on board and later reloads them. The
  balloons are split when both ride, and nobody gets the token.
- Freeze: Despawn 0x8004134C from ra 0x8007C870, a tunnel boat with a streamed passenger pointer. It hit the
  bystander in three of five runs with a coaster ride, and in none of four idle runs of 40 seconds.
- Tunnel: the partner is pulled into the boat for the whole ride, from anywhere. Both get the token.
- Dunk tank: the partner is moved to the host NPC, sees the scene and gets the token.
- Gallery: with an idle partner inside, the score fell from 8 to 2 and nobody won (g3, g6). In g5 both won. With
  the partner at the entrance the round works, but the token is not shared.
- Entrance gate: opens for both, but a partner who dies finds it closed (the flag is missing). When they open
  it again, the forwarded animation closes it for whoever opened it first.
- Theatre door: opens for both and is closed again for a partner who dies.
- Winter Tundra: the park portal opens for both live, but the flag stays 0 on the guest (guest side only tested).

**Working (Seen):** solo first rounds of all four attractions, the theatre menu (personal, no effect on the
partner), the superflame door terrain on both clients. Permanent superflame is personal: each player crosses
the gate. Injected: positions, balloon and target hits, dunk damage, gems, orbs and ten tokens.
**Not tested:** watching a film, real shots.

**Fix** (`mods/spyro-mp/native/levels/shores.c`): every client runs all the actors of the level. A message
carries the round of the dunk tank and whether the sender has the turn in the tunnel.

- Drawn rides: the car (moby 0 or 22) or boat of a player travels in their snapshot as the carried item, like Icy's
  glider, so each partner has one of their own even while the local player rides too.
- Boats (6, 13, 14; 0x8007C330) go round for ever, 1470 units every 10 ticks. AI +0 path, +4 to +0x17 motion, +0x18 to
  +0x20 passengers, +0x28 point of the path. AI +0x2C and +0x30 point to words shared by the three: next passengers
  and mode. Mode 0 runs, 1 asks for a boat, 2 brings it empty, 3 and 7 stop all three at the pier, 4 to 6 ride. The
  chosen boat has +0x49 at 1 up to the tunnel, 2 in the dark round and 3 on the way back, with somebody (0x2A0) next
  to Spyro. Passengers are replaced at the tunnel mouth (58378, 105492), where Spyro is parked while +0x49 is 2.
- One player leads the boats: whoever has the turn, or the lowest slot. The others stop theirs in modes 3 and 7 and
  correct a gap over 700, so the boat arrives, waits and leaves for everyone. The rider's boat and companion are
  drawn from their data and the local copy gets draw distance 0. In the dark round the snapshot keeps Spyro seated.
  **Seen** in pairs, both roles: gap 0 while stopped and under 600 on the move, no jumps, copies restored after an exit.
- Tunnel turns: one player at a time. Controller 15 in state 0 tests the pier (AI +4: centre, half sizes, angle) and
  the water for jumps (AI +0x1C) with 0x8003873C. On the pier it locks Spyro and sets +0x49 of the boatman (12) to 1,
  which starts the talk without 0x8003A98C. States 1 to 11 are the ride, then +0x49 = 1 again asks for the final
  talk. While a partner has the turn, the controller waits in state 0x70, the boatman refuses to talk and the pier
  is a wall. **Seen**: both roles, talking together, walking in, the rider leaving the level or disconnecting.
- Dunk tank: a partner's hit enters state 2 (0x80078AE4) directly, with animation 3 and terrain animation 0. State 3
  is skipped, because the thrower (actor 3) reads it as the local player's hit.
- Dunk tank occupants: mobys 8 (0x2BD), 7 (0x2BA) and 5 (0x2A0), for tank AI +0x20 modulo 3 = 0, 1 and 2 (their AI
  +4; AI +0 is the tank, +8 the seat height). State 0 sits, 1 or 2 is hit, 4 falls 0x40 a tick, 3 is hidden. The next
  one leaves state 3 (0x8007B278) only with camera mode 11 at step 1, so a partner without the scene saw an empty
  tank (**Seen** in the owner's game). The mod shares the round, and without the scene it moves the fall and brings
  up the next one itself. **Seen** in pairs: three rounds, alternate hitters, late join, crossed hits and a death.
- Dunk tank camera: the hit starts a camera (0x8001F24C) that only the thrower ends, when his update finds the tank
  in state 3 with his +0x49 at 0. State 3 lasts about 10 ticks. If his ball disappears then (AI +0x44 = 0, a partner
  took it) he is throwing the next one in state 4 and misses it: camera mode 9 and the lock 0x10000002 stay for ever,
  and the token is lost (**Seen** in an owner's guest game, read from its RAM, and in 4 of 4 runs that cleared +0x44).
  The tank now stays in state 3 until he takes over. Crossed hits in pairs also end well. Tokens 26 and 27 are
  given back if a later one is held, because the round (tank AI +0x20) counts from the highest token.
- Doors: starting animation 1, 2 or 3 at frame 0x3C is ignored. A flag that arrives after set-up opens the door and
  removes the keeper, like a load does. The guard of the superflame door (98) goes once the door is open.
- Rerun in pairs, both roles for the main cases: coaster, tunnel, dunk tank and gallery with the partner far, near and
  playing too, gate and theatre after a death, late join, superflame door opened twice, Ripto's flag in Winter Tundra.
  No freeze, nobody moved, same tokens. Later rounds won: gallery 2 and 3, three dunks and coaster 3, the last
  with an injected score. Coaster 2 was not won: without a player's input it crashes, alone as well as in pairs.
- Balloons and gallery targets stay personal, so a partner does not see them pop.

## Warps between homeworlds and the orb an NPC gives (2026-12-27)

- Game state 0xC, whirlwind warp: entry 0x8001AC40 (a0 = 0 leaves, 1 arrives), update 0x8001AF18. Substep 0x800698F0 is 0
  while the pad spins Spyro (88 ticks, `g_Spyro +0x260` hides him from tick 60), then state 5 loads. Substep 1 is the
  arrival: 33 ticks spinning up, then a glide to the landing point, then state 3 with substep 2. **Seen**, both ways.
- The pad is type 0x23B, update 0x8007540C in Summer Forest. AI +4 = level index it leads to. It despawns on load when
  0x8006B084 + index is 0 (homeworld not visited yet). Moby 204 leads to Winter Tundra.
- Game state 8, way into a boss: entry 0x8001A290, update 0x8001A2FC. Type 0x415, Summer Forest 206. Same substeps as a
  portal (7): 0 sinks into the pad for 17 ticks, 1 to 3 load, 4 falls in at the boss. Ghost falling in **Seen**.
- NPC gift: the talk state spawns a moby of type 0x80066F94 (0x71 = orb) at tick 30 of phase 3 (0x80067134), at
  0x80016BF8, state 1. Its parent byte (+0x3A) is the index of the NPC, or 0xFF from moby 255 on (0xB3 for 179 in Glimmer,
  0xFF for Elora 264). It bounces to Spyro in about 100 ticks and exists on that client only. Near tick 100 a second one in
  state 0 appears for the local camera. The end is a burst, 0x8003CA00(moby, 4), 32 trails of type 0x81. **Seen**
- Talisman: any gift other than 0x71 runs phase 4. Ticks 20 to 71 spawn a trail (0x81: AI +0 ticks left, +4 trail handle
  from 0x800502FC, +8 velocity) that closes in on (7 * NPC + 9 * Spyro) / 16, 0x1C0 above Spyro. At tick 80 the talisman
  appears there in state 0, with `[0x800670FC](12, 12, moby, 3)`, and bursts near tick 160. **Seen**
- Dialogue text header: a length byte, then pairs. 0x23 to 0x2D are options, 1 + type gives the talisman, 2 to 9 + type set
  orb bit 0 to 7. Idol Springs moby 209 gives type 0xD9 at the first talk.
- Orb update 0x80071AE8 in Summer Forest. Sparkles on each bounce: `[0x800670FC](4, 0xC, moby, 3)`.
- Mobys with a fixed model (table 0x80068C94 + 4 * type positive: orbs, gems, rocks) go to a second list, drawn by
  0x80046FD8. Animated ones (negative) are drawn by 0x80044504. The native renderer keeps only the last list of 0x80046FD8
  and reads the mobys again when it presents the frame.
- Pairs in both roles: the warp from its pad natively, the talisman of Idol Springs from its real dialogue, the orb with
  0x80066F94 written during a real talk with Elora (264) and with 179 in Glimmer. Captures of the watching client show the spin, the orb, its sparkles and the level's gems.
- The warp logs eight "reached no device" reads from 0x80044504 while it loads. The game does it alone too, and with the mod
  as it was before partners could see the warp. **Seen**

### Spyro's palettes by body part (player colours)

Found by drawing his faces in false colour from several angles and checked in play and at the title (2026-12-27).
VRAM positions of the 4-bit palettes. The purple of the body (hues 170 to 340) also appears in most of them,
so the palette names the other part and the hue separates it from the body. `k_palette_part` in
`games/spyro-2/renderer/layout.c` holds this table.

| Part | Player model (`DrawSpyro`) | Title screen Spyro (moby class 0) |
|---|---|---|
| Belly, chest, under the tail | 960,259 / 960,261 / 976,258 / 1008,261 | 752,96 / 848,0 / 944,272 / 704,96 |
| Wings | 960,260 / 976,257 / 976,259 / 976,260 / 992,259 | 768,96 / 784,96 / 928,264 / 928,272 / 640,96 |
| Horns | 992,260 | 928,280 |
| Crest | 1008,260 | 944,264 |
| Tail tip | 960,257 | 624,96 |
| Eyes, mouth | 960,258 / 976,261 / 992,261 | 688,96 / 944,280 / 832,0 |
| Body only | 992,257 / 992,258 / 1008,257 to 1008,259 | 656,96 / 672,96 / 720,96 / 736,96 / 800,96 |

- At the title, 624,96 also covers a small bit of the chest. Its vertex colours are pure greys and the tail tip's are tinted.
- The flame ribbon (0x80048F04) uses 4-bit palettes named by its texture words at 0x8006AA1C +0x10 and +0x14, and is additive.
  Its caps have no texture, only vertex colours.
- The engine's DrawSpyro hook dispatches 0x80041DBC again, so a mod override on it runs inside itself. Ghosts were
  drawn twice a frame for that reason. The body hid it, but flame and shadow added up.

## Enemies that squash the local Spyro without a distance check, 2026-12-27

NTSC-U. All moby updates were scanned statically for writes to the damage flags of the local Spyro
(g_Spyro +0x24, value 0x16 is the squash, which starts action 0x1A). Two enemies tested only their own state,
so a streamed copy squashed every player whose copy was inside its update radius.

| Actor | Native behaviour | Between clients |
|---|---|---|
| Colossus bull, type 0x118 | A hit within 0x500 units sets its moby +0x08 to 0 (0x800811C8, 0x80081420). The check at 0x80080864 squashes the local Spyro while it is 0. | A zero +0x08 is never applied from a snapshot. |
| Mystic Marsh brute, type 0x1F2 | Sub-state (+0x49) 1 at 0x8007D984 tests 0x800 units, then sub-state 2 at 0x8007DBBC squashes on every tick while AI +0x00 counts down. Sub-state 3 at 0x8007DD24 recovers. | A received sub-state 2 is applied as 3 with the timer at 0x78. |

- Moby +0x08 is the collision pointer. 0 means not solid, and the relink at 0x80041538 restores it.
- Seen in isolated pairs, both roles. Before: the bystander was squashed 2618 to 8390 units away in Colossus and
  4900 to 7400 in the marsh. After: only players inside the native range. Positions were injected in both levels, and
  the choice of attack in the marsh. The hits ran natively. How the copy looks has not been checked by eye.
- Crush 0x8F, Gulp 0x191 and the Fracture Hills plant 0x60 already had their own handling. The other enemies found
  test distance or contact with the local Spyro.

## Language: the European disc behind the USA code (2026-12-27)

Checked on the owner's dumps: SCUS-94425 and SCES-02104 (SHA-1 `c394b2d061b7ea6f693275f92a622191db57c7e5`,
317,730 sectors). Code in `mods/spyro-mp/native/spyro_mp_language.h` and the language disc of `core/psx/disc_image.c`.

- PAL disc: `SCES_021.04` LBA 24 (380,928 bytes), WAD.WAD LBA 500, SPEECH.STR LBA 145000 to 296059. USA SPEECH.STR is
  LBA 90000. The engine maps the PAL voices at LBA 250000 and the whole PAL disc at LBA 500000, past the booted disc.
- Level n = `[0x80066F54]` (0 to 28). WAD entry of its data: USA 15+2n, PAL 14+2n. The entry starts with {offset, size}
  pairs. Pair 3 is the text and object block. In the PAL entry pairs 3 to 7 are English, French, German, Spanish, Italian.
- The block, in the order the loader (0x8001C734) walks it: {size, voices of 8 bytes {s16 channel, s16 sectors, u32
  sector from SPEECH.STR}}, {size, count, mobys of 0x58}, a skipped chunk, {size, count, pointers} and {count,
  relocations}. `[0x80066F20]` points to the voices, `[0x80066F14]` to the mobys, `[0x80066D44]` is SPEECH.STR's sector.
- Talker AI: +2 next line, **+3 number of the last line** (there is one more line than that), +4 line being said, +0xC
  name, +0x10 + 4i script pointers. A script is {header length, control pairs, text, 0}. Pair (0x28, v) is voice v-1.
- StartDialog (0x80015BE4) calls 0x8003A0D8, which can change AI +2, and only then reads the script (0x80015D28). It
  writes prices over `^^` in that text. The dialogue drawing 0x80013BC4 reads the name from AI +0xC in every frame.
- 0x8003A98C, the talk check: within 0xA00, on foot, height from (z - s16 +0x38) to +0x320 above it, Spyro within
  0x20 of the NPC's facing (+0x46) and facing it within 0x48 (0x40 and 0x80 closer than 0x500), +0x4D not zero, state 0.
- All 678 lines of the 29 levels pair by type, last line and English text. Moby indices are equal except in level 2
  (197 is PAL 205, 209 is 216, 247 is 234, 267 is 279, 268 is 280, 269 is 257) and level 25 (47 to 49 are 238 to 240).
  One header differs: line 11 of moby 215 in level 5. The mod keeps the USA header.
- The USA text drawing (0x8004A374) already has the accents, as `@` and a letter that follow the plain letter: `@a` (or
  `@b` over an i) is an acute, `@t` a tilde, `@u` a diaeresis, in capitals after a capital. `@?` and `@!` are the opening
  marks. Decode them (`spyro_mp_disc_text`) before drawing one of these strings with ImGui or `draw_text`.
- **Portal signs hang on a letter the disc lacks.** The signs are objects of type 0x229, one per letter, +0x3C = glyph.
  The moby update of the home levels (10, 30, 50, 65; level 10 at 0x800765F0) reads the name from 0x800649B4 when the
  player comes near. A to Z are 0 to 0x19 and any other character 0x1A. After an `@`: a/b 0x1B, g 0x1C, i 0x1D, t 0x1E,
  u 0x1F. `.` is 0x20 and `-` 0x21. The USA model has 27 glyphs (0 to 0x1A), so accents, stops and hyphens read past its
  table, and the static draw can loop at 0x800472BC. Reproduced three of three times at the Idol Springs sign. The mod lends
  other names (`lang_signs`) during the update. Afterwards every sign reached in the three home levels had 0 letters past
  the end, with no hang.
- Fixed limits of StartDialog: 6 answer rows (0x8006A8B4), 35 row pointers (0x8006A8CC), 20 row offsets (0x8006ABA8) and
  2 prices (0x80067058). Checked offline over every Spanish line: at most 4, 9, 9 and 2, no voice past its table. The 2D
  text drawing cannot hang: an unknown letter after `@` only picks a colour. `%s` buffers on the stack hold 48 to 72 bytes
  and the longest text needs 33. Line 0 of moby 2 in level 21 has a blank for its price only in Spanish: the mod fills it.
- The 3D font (WAD entry 187, sub-file 2) has 41 glyphs: A to Z, 0 to 9 and `! , . - :`. It has no accents or `?`, so
  the engine draws an acute with its comma and a tilde with its hyphen.
- The mod's own strings live in `guest_alloc` memory, past 0x80200000. A reader that only accepts the 2 MB of the console
  finds an empty name.
- **The heading of a speedway's results is a picture in English.** With language 0 the results code (Ocean 0x80071380)
  calls 0x800520CC(sprite, 200, 30, 8) with the address of a table entry: 0x8006367C crashed, 0x80063680 time's up,
  0x80063684 won. In any other language it writes the text at 0x80061AFC, 0x80061B00 or 0x80061AF8 with
  0x8004D984(text, 256, 37, 0). Those three are empty on the USA disc and are at 0x8006603C + 4 * (13 + 5i) in PAL
  Spanish. The mod does that swap in the sprite call. Seen: crashed in Ocean, Metro and Canyon, time's up in Icy.
- **Slips of the Spanish disc**, mended by `lang_better`: both copies of Retry read "Reintent" and "Reintent.",
  "Vibraci@bon" has the wrong accent code, "Todos los algas" and "Tierras del Dragon". Its time's up heading,
  "@!SE HA ACABADO EL TIEMPO!", runs under the gem at the USA disc's position, so the mod writes a shorter one.
- `[0x80067118]` is a language number that nothing writes. Leave it at 0: the USA string tables hold one language.
- String tables, USA to PAL Spanish (pointer i): 0x80061930, 0x80061988, 0x800619E0, 0x80061A38 to 0x80065D7C,
  0x80065E14, 0x80065EAC, 0x80065F44 at 12+i. 0x80061AF0 (2) to 0x8006603C at 6+i. 0x80061B04 (43) to 0x8006603C at 28+5i.
  0x80063A9C (27) to 0x80068360 at 81+i. 0x80064720 (20) to 0x800693F4 at 60+i. 0x800649B4 (32) to 0x800697C8 at 96+i.
  Memory card messages (0x80063B74, 25 lines) have 33 lines in the PAL table (0x80068830), so they stay in English.
- Story scenes: 11, five WAD entries each (one per language) from 132 (USA, where only English and a second one are
  filled) and 131 (PAL: en, fr, de, es, it). Header: {ticks, pieces, mobys, start, size, offset of each piece, size of
  each piece}. A piece is two seconds: {sound offset, 0x6270, ...}, 44,100 samples of mono SPU ADPCM with voice and music
  mixed. PAL has 5/6 of the ticks (50 Hz), but the same pieces and the same sound size, so the sound can be swapped.
  The English sound is equal on both discs except in scene 3 (crush_intro).
- Overlay 34: 0x80073E48 opens a scene, 0x800742F8 streams it, and 0x80073C64(piece, number, two buffers) uploads its
  sound, which plays at pitch 0x7F8 (21,964 Hz). `[0x80068C3C]` is the WAD entry less 96, `[0x80068C48]` the piece,
  `[0x80068C58]` the number of pieces. The mod writes the Spanish sound in the piece before the upload.
- All 11 scenes recorded with `--skip-to-cutscene`: the sound matches the Spanish pieces (0.96 to 0.998, against less than
  0.8 for English). The mouths keep the English timing. The first eight "reached no device" lines of a scene started that
  way also appear with the mod as it was before this change.
- Seen running in Glimmer: text, accents, names, repeated lines, the switch in both directions, a Spanish host with an
  English guest, and the game without the PAL disc. Recorded sound matched the Spanish voices of mobys 27, 178 and 179
  (correlation 0.96 to 0.99) and the English one with the setting off. Idol Springs 197 and 268 and Robotica Farms 47
  opened in Spanish by log. The string tables are applied, but nobody has seen them on screen yet.

## Swimming, flight and scenes that draw Spyro (December 28, 2026)

NTSC-U, tick traces and screenshots of isolated runs with a character mod.

- g_Spyro +0x58 (mode): 6 speedway flight and superflight (action 0x21), 0x0A surface of the water (actions 0x2B still,
  0x2C moving), 0x0B under water (0x28, 0x29), 0x0C charging there (0x2A). +0xFC is the water plane. On the surface the
  position is the plane + 0x164, so the feet are at the level of the water.
- `[0x80066F90]` (level id) is 25, 35, 45 and 55 in the speedways. A bump there gives actions 0x15 and 0x19, modes 4, 9
  and 8, then the fall.
- Game state 7 is the flight through a portal. DrawSpyro (0x80041DBC) is called by the object pass (0x8004C534) and
  directly by overlay 34 at 0x80072B90 (loading and portal flight), 0x800733B0 and 0x80070EEC (title). The Spyro of the
  title screen and of the story scenes is an ordinary object instead.
- Portal record (0x80066F00): +0x00 is a point on one side and +0x30 one on the other, so both give its facing.

## Precision and smoothing of animated objects (December 28, 2026)

- An absolute vertex has steps of 2 units (x and z, 11 bits) or 4 (height, 12 bits). Object +0x4F is a size byte: the cull
  multiplies the translation by it / 32, so 64 draws the model at half size and 0 leaves it alone. The character mesh is
  stored larger and drawn with it to get finer steps. Verified on screen with sizes above 32.
- The engine smooths between ticks only the objects in its capture (`game_interp_capture_moby_array`). It walks the array at
  0x80066F14 and, since this date, the arrays a mod draws with `moby_cull_append`. The capture runs every VBL and the draw every
  second one, so the list must outlive the capture: emptying it each time made the objects vanish. Measured on a run in
  Glimmer: screen jerk of the character from 6.26 to 0.36 px, and every pose smoothed.
