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

## Steps for each level

1. List what the level can throw. Read the level's spawn function (pointer at
   0x800670B4) and every caller of it in the level's moby update. The overlay id for
   `override_ovl` is the level index plus 5 (Cloud Temples: index 23, id 28).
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
6. If more than one level needs it, move the Cloud Temples code to a shared header
   driven by a table (level, shooter type, projectile type, states, offsets) instead
   of copying it. This has not been done yet.
7. Record the addresses in `games/spyro-2/RAM_MAP.md`.

## Known so far

Check each of these again. Levels not listed have not been reviewed for this.

| Level | Status |
|---|---|
| Cloud Temples (52) | Done: warlock 0x1C9 with 0x20F, beast 0x1EB with 0xAB. No other type in the level shoots at the player. |
| Crush's Dungeon (26) | The boss fireball 0x90 already has its own replay (`crush_spawn`). |
| Gulp's Overlook (46) | Has its own module (`spyro_mp_gulp.h`). Review its shots against this guide. |
| Shady Oasis (42) | Rock throwers 0x14C (7, 24, 25, 148, 153) with rock 0x182. The held rock is local, so each client probably throws its own. Not tested. |
| Breeze Harbor (33), Zephyr (34) | The shared cannonballs (0xC2) are the players', not an enemy's. Their enemies are not reviewed. |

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
- Opening too many games. The limit is four windows, counting the owner's.

The harness used for this is kept in `.local/level-tests/` on the owner's PC. Its
README explains how to run it.
