# Enemy projectiles in multiplayer

How to make an enemy that shoots at the player shoot at one player only, with the
same projectile on every client. Written after doing it for the warlocks and horned
beasts of Cloud Temples (`native/spyro_mp_cloud.h`, section "fireballs").

## Task this guide is for

The owner wants every level reviewed and this applied to every enemy that shoots
projectiles at the player. Enemies that do not shoot are out of scope.

## The problem

Moby streaming covers the level's fixed actors, so an enemy's position, state and
death are already shared. Its projectile is a dynamic moby, which is never streamed.
Each client runs the attack itself and aims at its own Spyro. The result is one
projectile per player, and an enemy that faces a different player on each screen.

## The behaviour wanted

- The enemy goes for one player, the closest one (`we_own`).
- There is one projectile. Everyone sees it on the same path.
- It hurts whoever it touches, including a player who steps in front, and then it
  ends for everyone.
- Everyone sees the enemy face its target.
- Any player can still kill the enemy.

## How it is done in Cloud Temples

| Part | Function | What it does |
|---|---|---|
| Spawn override | `cloud_spawn` | Overrides the level's spawn function. If the projectile's parent is one of our throwers and we are not its target, it returns `v0 = 0`. Otherwise it runs the native spawn and tracks the projectile as ours. |
| Second shot guard | `s_fire_other` | No new shot for 25 ticks after someone else's, or a change of target right after a throw gives two. |
| Our projectile | `cloud_fire_ours` | Runs natively. Sends position, turn, AI bytes and life every 2 ticks, and its end. |
| Copy | `cloud_fire_copy`, `cloud_fire_show` | Spawns through the level's own function, overwrites what the spawn took from the local Spyro, and follows the received position. |
| Hit on a copy | `FB_HIT` | A copy bursts only when it touches the local Spyro. That client tells the shooter's, which bursts the original. If a copy bursts on a wall, it goes back to flying, since the original decides. |
| Late messages | `FB_DONE` | Keeps the id for 60 ticks so messages still arriving do not create the copy again. |
| Facing and attack | `cloud_fire_saw`, `cloud_fire_follow` | Everyone but the target holds the streamed yaw (+0x46) every tick and keeps the attack cooldown from running out. Unchanged snapshots are only resent every 30 frames, and the native update turns the enemy to the local Spyro in between. |
| Death | `cloud_held`, `cloud_beast_tick` | Stops snapshots while a hit is pending or the death animation runs, and whoever killed it announces the death. |

The message starts with the tag `'F'` and the level. It is dispatched in
`spyro_mp_world.c`, next to the cannonballs. Clear all state on a reload or exit.

`relink_bucket` already runs for every level after each applied snapshot. It keeps
a copied enemy hittable, so there is nothing to add per level.

## The shared module

`native/spyro_mp_shots.h` does the same for every level before Cloud Temples from one table.
What differs from the code above:

- Only throws at Spyro are held back. The return address of the spawn call tells them from
  throws at another actor, which are the same on every client.
- Most shots fly in a straight line or an arc, so the first position and velocity are
  enough and the copy flies natively. `SH_STREAM` is for those that roll, chase or come back.
- Messages can get lost, so the start goes twice and the end, hit and death three times.
- `attack` lists the states an enemy enters by looking at the local Spyro. If a client that
  is not the target enters one alone, it goes back to the last snapshot.
- `dying` must hold only states that always mean death. A state that also means hidden or
  waiting would kill the enemy for everyone at the start of the level.
- `words` marks the AI words that travel. Leave out pointers and sound handles.

Do not call 0x80041438 on a copy. It links a moby into its collision bucket and the spawn
already did it. Twice makes an endless list and the game freezes. Use `relink_bucket`.

## Steps for each level

1. List what the level can throw. Read the level's spawn function (pointer at
   0x800670B4) and every caller of it in the level's moby update. The overlay id for
   `override_ovl` is not always the level index plus 5: Skelos Badlands is 14 and Autumn
   Plains 15. Look for `OP_OVLID_..._level_NN` in the SDK's `openpete_sdk_symbols.h`. A
   wrong id disables the whole mod at boot.
2. For each spawned type, decide whether it is aimed at the player, an effect, a
   drop, or something a player shoots. Write down all of them, also the discarded ones.
3. For each shooter, find the state that waits, the cooldown, the state that throws,
   and what the death state spawns. A dying enemy may drop the same type, and that
   one must not be suppressed.
4. For each projectile, find the flying and bursting states, life, velocity, what the
   spawn reads from Spyro, and pointers to local objects such as trails or the parent.
   Never copy those pointers.
5. Check that the native caller accepts a spawn that returns 0. If it does not, stop
   the attack earlier, in the state that starts it.
6. Add a row to `shot_kind` in `native/spyro_mp_shots.h` (and the level's spawn function to
   `shot_level`). Cloud Temples still has its own code.
7. Record the addresses in `games/spyro-2/RAM_MAP.md`.

## Known so far

Every level before Cloud Temples was reviewed and fixed on 2026-12-24. The list of shooters
comes from the disassembly (levels 10 to 52). Before the fix each client got its own shot.
"Checked" means isolated host and guest pairs saw the same shots, aimed at the closer player.
Positions and some states were injected.

Kills were tested with real pad input (flame and charge), from the host and from the guest,
with the other player always closer and the attacker arriving after the enemy had moved. Both
clients saw every enemy that the game lets you kill that way die. Glacier's 0x4F, Zephyr's
0xC7 and Fracture's 0x11 only accept a flame and Magma's 0x13E only a charge. Not covered: a charge at Zephyr's
flying 0xC0, and any kill of Scorch's monkeys, whose code never reads damage.

| Level | Shooter and shot | Result |
|---|---|---|
| Cloud Temples (52) | 0x1C9 with 0x20F, 0x1EB with 0xAB | Fixed in its own header. No other type shoots at the player. |
| Aquaria Towers (22) | 0xA3 with shot 0x11F | Checked (161), with a player stepping in |
| Sunny Beach (23) | 0xAF with shot 0x11F | Checked (21), with a player stepping in |
| Skelos Badlands (31) | 0x26 with 0x27 | Checked with few shots (58) |
| Crystal Glacier (32) | 0x4F with 0x9D | Checked (28, 29), with a player stepping in. Also throws at a fixed actor. |
| Zephyr (34) | 0xBF with 0xC1 | Checked (0, 136, 137). Most of the others shoot a fixed target. |
| Zephyr (34) | 0xC7 with 0x14D | Checked (20), with a player stepping in and a kill |
| Zephyr (34) | 0xC0 with 0xC1 | Checked at its fixed target. No shot at a player was seen. |
| Scorch (41) | 0x1DC with 0x1C5 | Checked (24), with a player stepping in and a kill. Attacks only if its target's camera sees it. |
| Scorch (41) | Monkeys 0x1A8, coconut also 0x1A8 | Checked with two shots (38) |
| Shady Oasis (42) | 0x14C with ball 0x182 | Checked (7, 153): same velocity on both, a player stepping in, a kill from each client. The first version never shared it (2026-12-25). It holds the ball until its target's camera faces it (within 0x18 of 256) with a clear line. That is native. |
| Magma Cone (43) | 0x13E with 0x13F | Checked with few shots (1, 2, 3), with a kill |
| Fracture Hills (44) | 0x11 with 0x8 | Bees from a tree. Fixed on 2026-12-25: the copies steered at the local Spyro and also hit the player further away. The copy now follows the streamed velocity. Checked (22): only the closest is hit, or whoever is in the way. It does not attack beyond 0xC00, which is native. |
| Mystic Marsh (51) | 0x1FC with 0x26F, which splits into more 0x26F | Checked with the attack forced (9), with a player stepping in and a kill. The shrapnel is harmless and local. |
| Robotica Farms (61) | 0x175, whose shot is of its own type | Checked in pairs: same target on both clients, and ten kills with the partner closer. Those kills showed that a snapshot arriving on the tick the enemy starts to die revived it. `shots_stale` now covers that tick in every level (only rerun here). |
| Metropolis (62) | 0x291 with 0x29E | Checked in pairs: same start and same path on both clients. It stops after a few throws in single player too. |
| Metropolis (62) | Saucers 0x252 with 0x1BE | Checked in pairs: same start and same path. The enemy keeps a pointer to the shot it holds at AI +0x3C (`SH_HAND`), which must never be streamed. |

Out of scope: Crush, Gulp and Scorch's three flagkeepers on carpets (0x1A6), which the owner
confirmed are fine. Cannons 0x10E and the Breeze Harbor gun 0x173 belong to the players.
Magma's lid 0x401 throws at fixed points. Metropolis's 0x24F fires along its own yaw. The other levels have no ranged attacker that
hurts the player.

Throw addresses are in `games/spyro-2/RAM_MAP.md`, "Enemies that shoot".

## Tests

Each case has to fail on the old build and pass on the new one. Swap host and guest.

- Both players near: one projectile, same coordinates on both, one player hurt.
- The other player closer: the target changes.
- A player steps in front: only they lose health and the original ends.
- The target changes right after a throw: no second projectile.
- The target dies or leaves with a projectile in the air.
- Kill it with real fire (Circle, pad 0x20) from each client while the other stands
  closer. Injected damage does not test whether the flame reaches it.
- Repeat that kill with the attacker arriving after the enemy has walked.

Mistakes made the first time:

- Fixing the first enemy that matched the description. Match the type in the owner's
  running game with `scripts/dev/read-ram.py --near`.
- Testing only with both players standing beside the enemy from the start.
- Holding a test player in the air without clearing its velocity (+0xA0). The other
  client then sees it elsewhere and both think they are the closest.
- Aiming with the byte +0x0E. Spyro's real yaw is the 12-bit word at +0x6C.
- Pairing shots by the time they appear. Two personal shots thrown together look like one
  shared shot. Compare their velocity and check that one client owns it and the other has a
  copy. Put both players on the same side, facing the enemy, so that both could be shot.
- Checking only the launch of a shot that steers. Its thrower can keep aiming at the local
  Spyro in flight. Measure how close it gets to each player on both clients, and count the
  hits on the player who is not the target.
- Waiting for a state that lasts less than a tick. A shot can leave the hand and be flying
  before the mod looks. Test for "at or past" the state.
- Letting the test player sink into the floor. Flames then miss, also in single player. Hold
  it about 360 above the enemy's origin and compare with a solo run before blaming the sync.
- Holding both players at the same distance. The owner then flips on every tick.
- Opening too many games. The limit is eight windows, counting the owner's.

The harness used for this is kept in `.local/level-tests/` on the owner's PC. Its
README explains how to run it.
