# Notes for coding agents

SpyroMP aims to run all three original Spyro games natively with online
multiplayer, starting with Spyro 2. This repo is our MIT OpenPete fork
(upstream remote `upstream`). OpenPete's mod loader and SDK support mods.
The Spyro 2 online implementation lives in `mods/spyro-mp/`. The earlier
standalone PSXRecomp port is available via the `psxrecomp-port` tag.

## Multiplayer design

- When a platform launches the local player, keep the trigger, linked
  actors, countdown and terrain playback local. Share unlock progress.
  Rearm after the impulse fires and check for a second lock before takeoff.
- For actor-built platforms, compare the spawned collision actor with
  its parent on both clients. Test landing and jumping. Equal parent
  coordinates can hide a missing or sunken collision surface.
- When a setup child can respawn in another slot, exclude its initial
  instance from replicated despawns too. Test a stale owner link after
  an unrelated actor reuses the slot.
- For automatic conversations, check whether the actor locks the player
  during the lead-in animation. Keep the request local before that lock.
  Test the last enemy dying on either side of the final rescue.

- When a scripted walker keeps its path cursor outside its AI block, let one
  client lead it and send the cursor with the pose. Resolve two claims by the
  furthest cursor. Mirror the items it eats from the leader's list, and send the
  leader any item a partner spawns.

- For respawning targets, distinguish a native revival from an idle actor
  created by a checkpoint reload. Compare the same target IDs after one
  client dies. When all players leave a moving platform, verify that its
  builders reach the final positions on both clients. Matching snapshots
  can still leave both copies paused halfway through the animation.

- For bosses, check which AI fields own temporary actors, trail buffers
  and sound handles. Keep these local even when the fixed boss has the
  same address on both clients. Test a reload while another player fights
  and check that a snapshot skipping cleanup releases local children.

- Look in a boss's AI block for timers that act on the local Spyro after a hit.
  Keep them local, or one player's hit is applied to everyone. Test it with the
  partner far away.
- When a boss uses items that its helpers drop, give each item an id shared by
  all clients and let only the leading client drop them. Send links as ids. Let
  whoever launched the item count its hit and take the lead with it. Test a hit
  with the partner closer, a late join, and one player dead at the victory.
- For fights in several parts, let each client play the scenes between them and never follow a
  client that is in an earlier part. Send the phase with the leader's pose and let whoever is
  behind skip ahead. Check the last hit of a part landing just as the lead changes hands.
- When a message carries a list, check its size with the list full. An oversized one is dropped
  without a warning, and the test with one item passes. Add a `_Static_assert` on the maximum.

- For shared water changes, probe nearby dry platforms and pools after
  the last fill. Test entry both on foot and already diving with no
  surface plane. Blocking a new dive can leave an existing one active.

- For timed courses, check each set of removed targets against the native
  score. Switching modes can remove every unused target of the same type.
  Test remote hits beyond the local actor update radius.
  When confirmation awards the prize, test a late join before anyone
  confirms, then retry on one winner and check the new clock and gem total.
  Keep the completion flag separate from the current attempt's targets.
  A player on the results screen can still announce a win without joining
  the next attempt. Match the attempt and challenge mode before merging hits.
- For shared countdowns, sync elapsed time and derive bonuses from the
  objectives already scored locally. Let pending hits run before timeout.
  Test a player falling early, then have the survivor score and finish.
  Check that a disconnect releases anyone waiting at the retry menu.
- For disabled native menu actions, trace cursor movement and confirmation
  in the same frame. Block only the unavailable action and keep Exit usable.
  Check whether the native blink selects palette entries. Reuse its timing
  for the disabled label and hint, then verify adjacent labels keep their
  colours and the original highlight returns when the action unlocks.

- In each new level, look for actor types that an earlier level already needed a
  module for, and enable it there. The register holding the actor can change per level.

- When a replica skips native movement, verify its local collision bucket
  after crossing a cell boundary. Test the actual attack from the guest.
  Injecting damage directly only tests the reaction to an existing hit.

- When merging saved flags, look for a separate native total and recount it the
  way the save loader does. Scripts can test the total while the menus read the
  flags. Skip flags of levels that lack the item, since bosses can reuse them.

- For reversible objectives, restore both ends of each object link and
  rebuild reservations from live actors. Check deaths before and after the
  award. If native cleanup visits a removed actor again, ensure its bucket
  index is -1 after unlinking. Test the reward while the dialogue stays open.

- For shared consumables, compare the HUD, pickup IDs and occupied sockets
  on both clients. Keep placement timers local. Test a checkpoint reload,
  then have everyone leave and re-enter without restarting. Clear visit
  state on exit even when the next load reuses the same addresses.

- Orb challenges share live progress, including mistakes and simultaneous
  contributions. Preserve the native dialogue, camera and relocation for
  whoever triggered them. Joining a room must not roll back its progress.
- For every orb, check two common regressions separately. Completing the
  objective can teleport everyone to the reward NPC or start the cutscene
  for everyone. Keep a bystander far away and compare position, camera,
  dialogue and control before, during and after the award. Shared progress
  must not move bystanders or interrupt their play.
- Have A accept the mission and B finish it, then swap host and guest roles.
  Record who receives the orb, who moves and who sees the scene. In separate
  runs, have A die or disconnect before completion. Check whether B can
  finish or restart, then verify progress when A respawns or rejoins.
- After B finishes, have a non-finisher talk to the reward NPC, especially
  if they missed the orb. Check the actual dialogue, orb flag and totals on
  both clients before and after talking. Flag missed or duplicate awards,
  stale invitations and blocked follow-up missions.
- The host sets room-wide gameplay cheat permissions. Guests never bring
  their own permissions into a room.
- Trace each native conversation through the action that starts it, including
  follow-ups after a camera move or checkpoint zap. Keep personal NPC state
  and its linked cutscene controller local via `local_script_actor` or
  `mark_local_links`. Sync the objective through its gameplay actors or
  events. Check both send and receive paths, including late-join summaries.
- For repeat NPC challenges, verify the dialogue selected by StartDialog
  after shared progress arrives. The saved reward and actor phase can both
  be correct while the NPC still selects the first invitation.
- For rides and launchers, check whether the native update tests who is on
  board. Many write the local Spyro's position or velocity from the actor
  state alone, so streaming that state moves or kills a bystander. Compare a
  partner beside the actor with one at the level entrance, then fail the ride.
- For enemies that grab, swallow or carry the player, let whoever is caught own the enemy until
  release, at any distance. Park the copies in a state that the native update ignores but that
  keeps the animation. Test the partner at the level entrance, beside the enemy, killing it
  mid-grab, and the caught player disconnecting.
- An enemy can squash the local Spyro from its own state alone. Never apply that state from a snapshot.
  Test with the bystander outside its reach but inside the copy's update radius, or the bug stays hidden.
- When a landing starts a scene and a checkpoint reload, share the terrain change
  but keep the scene for one player. Test both landing within the network delay.
- In a challenge with several targets, the zap and reward scene go to whoever ends
  it, not to whoever started it, unless that needs excessive complexity. Everyone
  still gets the orb. Test host and guest finishing, two last hits crossing and
  the finisher dying before the thanks. The native end can start before the last
  target has despawned, so hold it until the hand-over.
- A shared challenge should outlive whoever started it. Keep its progress while
  another player is in the level and let one of them take over if the starter leaves.
  Test the starter dying, everyone dying together, and the new leader dying alone.
- When a round changes hands, send the script's cursor, timers and targets with the
  poses. Block the old leader's checkpoint dialogue before its first update, or it
  restarts a round someone else is playing. Measure "near" from every remaining
  target, and have the test partner follow the round.
- Before calling a death handled, check what the native script does on the ticks
  before the reload. It may cancel the challenge first and broadcast that as its end.
- A native scene can walk the local Spyro along a path. Streamed to a partner
  elsewhere, it can walk them off a ledge. Trace the partner's position and health
  through the whole scene, not only their camera and lock.
- When a scene starts from a link to another actor, withhold that link from everyone
  but the finisher and restore it on a death, an exit or when a player ends up alone.
  Stop snapshots as soon as a hit is pending, or the copy claims it too.
- When a session can end mid-round, restore every actor held as a copy before
  clearing the mod state. Test the leader disconnecting during the round.
- When a counter only changes on the client that removes the actor, a network
  removal leaves it behind. Split the targets between both players, then fail
  and retry: removals replayed after the reload can make the goal unreachable.
- Automatic reward dialogues are refused while another player streams the NPC.
  Test each award with a partner beside the NPC as well as far away.
- When a ride is kept local, a partner no longer sees it move. Draw the idle
  local copy under the rider and restore its position before the native update.
  Compare a suspicious replay with a solo run before calling it a sync bug.
- When a script changes the state of a group of actors, check who streams each one.
  A partner's snapshot with the old state can undo the change, on both clients. Test
  every instance of a scripted actor in the level, not one per type. Each may move
  different objects.
- When reusing a native line-of-sight check, test one point in plain sight and one
  behind a wall. A check that always gives the same answer passes half the tests. Look
  at what the native caller changes first, such as hiding the watcher's own body.
- When a failed attempt restarts on a condition each client checks alone, such as
  hiding, make it wait for whoever failed too. Give that wait a time limit, so an
  idle player cannot block the others.
- When one player leads a chase or escort, hand the lead to whoever actually follows
  the actor. Test the starter standing still while a partner completes the whole
  route, through every door and up to the reward. Look for fail timers in other
  actors, such as doors, that only check the local Spyro.
- When one player leads a scripted actor, claim it when the conversation opens
  and keep the claim at any distance. Others hold a copy in a state the native
  update ignores. Test both players claiming inside the network delay, and
  check that the loser's camera mode and HUD are released.
- Before a native script removes a linked actor, check that the network has not
  removed it already. A second Despawn can loop forever.
- For area cameras, test actual play positions and exits. A trigger that
  starts a round may cover only the approach to the arena.
- For timed waves, check whether fixed and spawned actors share a type.
  Identify the spawned actors by their local controller link. Keep one
  spawn schedule and verify its cursor on retries in each round.
- A recent network update alone cannot identify who requested a conversation.
  Spyro 2 consumes the talk queue before `StartDialog`. Preserve the native
  eligibility check and test automatic dialogue, Triangle and the spectator
  separately. See `games/spyro-2/RAM_MAP.md` for Glimmer and Idol Springs.
- For desyncs, compare the same actor on both clients. Check AI allocation
  boundaries, local pointers and shared data before copying memory. The last
  fixed actor can have a zero inferred AI size despite needing motion data.
  Check adjacent actors with identical AI pointers. A marker with no storage
  can otherwise overwrite a local controller through an unrelated update.
  A streamed pointer to a locally spawned object can name a slot already freed
  on the other client. A native write there can freeze its game. Test enemies
  that hold or throw objects with the partner far away.
  When a controller spawns linked effects, share the triggering event and
  let each client allocate and remove its own children. Test overlapping
  removals and an observer outside the activation radius.
- When snapshots of an actor stop, look for a condition that never clears, such as
  damage the native code ignores in that state. Also check a copy so far from the real
  position that its client believes it is closest but is out of sending range. Neither
  side corrects the other then. Move a copy away by hand and check that it returns.
- For carried objects, check which states read the local player or camera.
  Share the resulting launch vector and keep aim targets and sound handles local.
- For one-way doors, check whether starting the animation again closes it.
  Share completion so duplicate messages and late joins preserve progress.
  Check mesh and collision tracks separately, since their end frames can differ.
- When a shared counter sits inside one actor's AI block, that actor's snapshots
  overwrite it. Derive the count from the completed actors, then restore actors,
  count and terrain together after a death or late join. A partner's freshly
  reloaded copy must not undo actors that are already completed.
- When a partner can hit the copy of an actor someone leads, let the native update
  see the hit before clearing it, then replay it on the leader's. Ignore hits while
  a scripted scene waits for that actor's animation.
- When a dying enemy frees or wakes another actor, find where it writes that signal. It can be a
  single write on the client that reads the hit. A partner closer to the freed actor never gets it and
  undoes it for the attacker. Repeat the signal on every client until the actor leaves. Test the kill
  with the partner beside the freed actor, not beside the enemy.
- When freeing an NPC for a player who skipped the scene, set the story flag too.
  Talk to them from that client and check that the orb is really awarded.
- When the mod moves a copy of an actor, update its drawing sector and its zone
  byte (moby +0x52) too. A stale one makes it blink with the camera angle,
  although its position is correct. Check with the partner following the actor
  into another area.
- When a copy of an NPC is released, compare the dialogue index, the live orb
  masks and the facing with the leader's. A probe that writes the dialogue stage
  before talking hides this. Let the native code choose the line.
- While a leader reads a dialogue, check what the others see. Release the actors
  the dialogue does not use, or they stand frozen until it closes.
- When a scene ends in a shared result, share its start too. Waiting for the end
  leaves the object untouched for everyone else until the scene is over.
- For terrain raised by an actor, a streamed "done" state leaves the ground flat
  for anyone who was not there. Send the fact and let each client's own actor
  play it. Test a late join, a death and a partner standing on the spot.
- When one actor starts a camera and another ends it, check what happens if the second is busy during the hand-over.
  A partner can keep it busy, for example by taking the ball it gives out. Keep the first one waiting for it.
- Progress can also sit in payment entries with price 0, such as doors and tokens, which the payment merge
  skips. Compare those flags on both clients. Then have the partner die and use the door again: a missing
  flag closes it for them, and reopening it can close it for whoever opened it first.
- To show a ride from outside, start from its arrival, not from the moment Spyro is on it. If the vehicle belongs to a
  group that moves for ever, let one player lead the whole group. Compare both clients by wall clock while it stops.
- When a scene stays with one player, check what else reads its camera. Actors that wait for a camera mode never
  change for the others. Compare every actor of the attraction after each round, not only the one that was hit.
- When a ride takes one player at a time, look for every way to start it. Walking into an area can start the talk
  without the usual check. Hold the turn until the final dialogue closes, and test the rider leaving or disconnecting.
- When restoring a completed switch, check linked NPCs that wait for the
  moving state. Test their dialogue both before and after a remote press.
- For one-time objectives with several actors, merge completed actor IDs and
  derive the count. Sample local hits before applying remote updates so a
  replay cannot claim the last hit. Test concurrent and duplicate hits.
- For a cutscene that consumes a shared terrain animation, test a second
  player entering mid-scene. Track playback separately from completion and
  expire the playback flag if the first player disconnects.
- For pressure plates and other objects that test whether the local Spyro
  stands on them, never stream their state or forward their terrain
  animation. Run them locally and send each player's press, then hold the
  native object down on receivers.
  If a linked actor can latch a plate permanently, merge that latch
  separately from temporary presses and keep it across checkpoint reloads.
  Verify distant doors after terrain setup. The plate may stop updating
  offscreen or reload as pressed while its collision track stays closed.
  Verify live collision triangles after playback. Setting a stopped track's
  frame can leave the old triangles in place. Resume closed tracks separately.
- An object that an NPC throws in a script may take its aim in a single tick. A streamed copy that arrives
  in the air has none, misses, and its despawn removes the good one. Run it on every client. Test with one
  player beside the NPC and the other beside the target.
- Player projectiles are dynamic mobys, so moby streaming never carries them.
  The copy only shows. Whoever fired decides what it hits and holds that object
  for two seconds (`shot_damage` and `hit_tick` in `world/player_shots.c`).
  Announce the spawn and respawn it through the level's spawn function.
  Overwrite what the spawn took from the local Spyro or camera. Check its
  first update for line-of-sight tests against the local Spyro.

- Enemy projectiles have the same problem. If each client runs the enemy's attack, each
  one aims at its own player. Let one client throw it and stream the position. Keep the
  copy harmful, and let whoever it hits end the original. Test a partner stepping in
  front, and a change of target right after a throw. The thrower also turns to the
  local player between snapshots, so hold its streamed facing and block its own attack.
  `actors/shots.c` does this from a table. Share the death too, or a closer partner's
  live copy revives the enemy.
  Follow `mods/spyro-mp/ENEMY_PROJECTILES.md` for the full method, the levels already
  done and the tests.
- When the owner describes an enemy, identify its type before fixing it. List every
  type in the level that spawns something aimed at the player and check them all.
- After fixing an enemy, kill it with real fire from each client while the other one
  stands closer. A long death animation can be undone by the partner's live copy.
  Repeat with the attacker arriving after the enemy has walked. Two players waiting
  beside it from the start hide a copy left in its old collision bucket.
- When a test holds a player in place, compare the position each client publishes with
  the one it holds. The game can push the player back and fake a desync.
- For balls that Spyro bites and spits, add a row to `actors/balls.c`. Each client runs whatever drops
  them, and all share a drop number, who took it and how it fell. Test the second ball too, since the
  first can look synced by luck. Then test two bites at once, a death with it in the mouth, a late join
  and a hit with the partner closer to the target. While a ball is in a mouth, check on the partner's
  screen that it is neither drawn nor solid. Its position can stay where it was taken.
  Repeat with the partner at the level entrance. The game deletes distant objects by itself, and
  announcing that as a pickup makes the dropper refill for ever.
  Compare with a solo run how many balls can exist at once. If the original gives one at a time,
  the other clients' droppers must wait too while somebody carries it.
- For platforms that several players can weigh down, streaming one rider's copy ignores the others.
  Run the physics on every client, add each remote rider's weight and let one rider correct the
  angle. Test opposite ends and one player getting off.
- Local objects that a player can hit or launch still need that hit shared. When a spawner stops,
  check that both clients are left with the same objects. Apply an event before the summary in the
  same message that marks the object as used, and test both players hitting it on the same tick.
- When every client evaluates the same group count or item counter, hold
  back the final value until one finisher is chosen. Filtering the zap
  afterwards still leaves the queued dialogue and camera behind. Leave the
  native reward conversation queued for the others to start on approach.
- When a replayed hit runs the native update, that update adds to the counter again. Subtract the
  replays still pending, or the total can reach the goal for one tick. If killed targets come back
  on a timer, share a count of falls and returns instead of a set that only grows.
- When a counter is held back this way, check every reader, including the level's
  HUD update. Compare the number on screen on both clients after each step and
  after the award.
- When a breakable spawns its reward from its own update, a replicated despawn
  must spawn that reward too. Check whether the game marks the breakable collected
  when it breaks or when the reward is taken, and remove the other copies once taken.
- If an enemy drops a required item locally, share the hit and the pickup
  as separate events. Sharing only the despawn loses the item for everyone
  who did not see the drop, including after a death or a late join.
- A native death can freeze outside the actor's update radius. Finish it
  with a timeout on clients that are far away.

- Compare a failed challenge with single player. If the native reload
  resets its enemies, a surviving client's summary must not kill them again.
  Tag challenge kills with an attempt and restart every client together.
  Check that the enemy that starts the challenge is still alive on resume.
  Never return an enemy to a walking state after its path has ended.

- When replaying a hit on a fixed actor, test it with the actor far from the
  local player. Idle actors outside their update radius (moby +0x4A) never
  read the damage. An actor that relocates can land outside it halfway.
- For targets shot from a distance, put the partner closer to the target than
  the shooter. The closest player owns the actor and can undo the hit.

- Test hidden enemies before activation and on the first shared action.
  Check pending damage before replacing their local visibility.
- When a streamed enemy consumes a link or despawns, check which local
  effects the skipped update would have triggered on the linked actor.
- For reward sequences, trace the camera through every timer and back to
  gameplay on both clients. An orb bit and a successful zap alone do not
  verify the scene.
- Check the challenge HUD after reward teleports. The native script may
  expect the player to walk through an exit trigger to clear it.
- Test ending an introduction outside the challenge area. A prop may
  already be idle when control changes hands, so publish its first free
  position even if no motion or score change remains to send.

- Before keeping an object local or streaming it, look for a second record that draws part of it.
  Portals keep their scenery outside the moby, so a streamed "open" state shows an empty frame.
- A Yes/No answer starts a second dialog on the same NPC, after the payment. Never refuse a dialog
  of the NPC the local player is already talking to. Test the answer within a few seconds, with a partner beside
  the NPC. A slow scripted answer hides the bug.
- When a reward scene can run with a partner in view, repeat it with
  `OPENPETE_POLYBUF_GUARD=1`. A crowded scene can leave less room in the primitive buffer than
  drawing one more player needs, and the overrun freezes the game.
- When a run freezes, search its log for "reached no device" before the hang. A bad read can come
  many seconds earlier and point to the event that caused it. Repeat the case several times: a
  freeze in one run of three looks fixed after one good run.
- An enemy that shows its projectile before throwing it keeps a pointer to that local actor.
  End its streamed AI before the pointer.
- When something explodes only against the local Spyro, share the explosion too. Identify thrown
  objects by the number of the throw. Matching them by distance fails, since the network delay
  puts the two copies far apart.
- Damage is not replayed on the other clients, or each one claims the last hit. Give the object to
  whoever hit it and let the usual snapshots and despawns tell the rest. Do not send it while its own
  update has yet to read the damage, since the flag travels inside the object.
  A finisher test with contact flame or injected damage does not cover shots. Fire real ones
  from far away, with the starter as host and as guest, and from outside the challenge area.
  Also force a shot that misses for the shooter and hits the copy.
- When someone joins a shared rhythm, such as an enemy's throws, let whoever was there keep the lead.
  Send the objects already in flight, and drop a late order instead of playing it out of step.
- When a copy of a lift or door can be blocked by the local player, keep the wanted position until
  the copy reaches it. A single order that is refused leaves both clients on different floors.

- While the chat is open it blocks the pad, so its text field must take the focus back if another window
  steals it. Test chat with two typing clients started at once, in every game state.
- The injected `shot` leaves out what the mod draws with ImGui, such as names and chat. To check that, capture the
  window of your own test run with `PrintWindow`, and use a window near 1440x810: small text hides at 640x432.
- Two windows on one PC never test the way between two homes. Run a room against SpyroWorker's `test/local.mjs`
  with `OTHER_NETWORKS=1`, `WRONG_PORT=1` and its simulated router. Never take an address from an HTTP request
  for the game's UDP socket: it can be IPv6 or belong to a VPN.
- The owner wants the room service to find rooms only. Game data goes through the host, never the Worker.
- An override can run inside itself, because an engine hook may dispatch the same address again. Guard it and count
  the draws per frame. An opaque copy hides behind the first, so check something additive, such as the flame, on the partner's screen.
- The mod loader applies a saved setting a moment later. A page that saves and is reopened at once must keep its own
  values, or it shows the old one. Test going back to the list right after each change.

- A mod whose code fails to build is missing from the loaded table, so a list made from that table looks empty. Read
  `openpete_mods_refused_at` as well. Mods with `src/` also rebuild whenever the staged SDK changes.
- The engine can read what a mod sets for a draw before the mod's override of that draw runs.
  Set it before calling the draw, not inside the override. Compare how each player sees
  themselves as well as the partner, since only one of the two may fail.

- To replace the player's model, keep the game's own draw and hide only the model (`player_draw_hidden`). The engine ties
  the shadow and the flame to that draw, so skipping it loses both.
- A moveset test must send its buttons through the injected pad. Filling in the move struct skips the pad filter, and
  a press that leaks for one tick goes unseen. Hold each button past the end of its move too.
- To know whether a hit landed, compare the damage bits before and after it. An object that never reads its bit keeps it
  for the whole level, so a test for "any marked object" works until the first one is hit and then never stops.
- To show another player's object, check whether its model is animated or fixed. Each kind has its own draw pass, and a
  second call to the fixed one hides the level's own gems and orbs. Add the copy to the level's array and keep it there until
  the next update. A log of the received data does not prove it is drawn, so capture both windows of the test pair.
- A parent byte holds the moby index only below 255, and 0xFF above. Test a rule about parents with one NPC on each side of
  that limit, in two levels. A test with Elora alone passed while every NPC with a low index failed.

- To show another language, lend the text and voice to the native call and put the originals back. Never leave them in
  actor memory, which other players receive. Test the repeated line of an NPC too: a count that is really a last index
  leaves that one line in the old language and passes every other test. Run a pair with a different language on each side.
- Text lent from another disc can hold a letter this disc has no model for. Find every reader of the table, 3D letters included,
  and compare the characters and lengths with the limits of each one offline. Then walk up to the object that shows it.
- An object that a mod adds needs its own place in the engine's smoothing between ticks. Without it the object steps at 30 Hz while
  the camera moves at 60, which the player sees as a tremble. Check `prevkf=1` with `OPENPETE_MOBY_POSTRACE_CLS=<type>`, not screenshots.
- When importing models from another game, place all of them with the same axes. One mirrored axis turns every face inside out:
  compare the sign of the mesh volume with a model that already looks right. View it from behind, where the inside shows.
- A clip from another game that stops halfway may be a transition, not half a cycle. Compare its first and last pose with the other clips
  before mirroring it: Crash's fast kick was his way of stopping.
- A moveset that hides a button takes away whatever a power-up does with it. List what each button starts under every power-up,
  on ice, in water and with something in the mouth, and let it through there.
- An active mod must never change a player who did not ask for it. Offer it in a menu, with the original as the default.
- After every mod change, compile and copy the updated mod into the owner's local
  `.build/SpyroMP 2/mods/` and verify the installed copy. Preserve local settings
  and data. Ship only Crash as the example mod in public builds.
- The owner's staged game finds no compiler. `scripts/dev/stage-mods.sh` installs the bundled mods with
  their compiled `.build/`, and both build scripts run it. Check a copy of the installed folder with `OPENPETE_MOD_CC` unset. The test script compiles, so it hides this.
- Never put data from a disc in the repository or in a mod's object. Read it from the player's image into the mod's `data/`, and say on
  screen which disc is missing. When porting an extractor, compare its whole output with the old one before deleting that.
- Reproduce a hang before fixing it, and repeat the same case after the fix. A theory that fits the log can still be wrong.
- A text that loses its last letters may have run out of vertices, not of width: the 3D letters of a page share one buffer
  (`MOD_DRAW_VERTS_MAX`), and the last text drawn pays. Test each page with the longest names in Spanish.
- When a translated screen keeps one text in English, it may be a picture. Look for a language check in the native code
  first: the game often has the branch that writes the text.
- Test runs copy the owner's multiplayer settings. Never let one open or look for the owner's room: `run.sh` empties it.
- Hiding an effect does not hide the particles and sounds it starts. Look for every routine that spawns them, and compare
  with captures of the original at the same moments.
- In a room only the host's mods count. When a mod is loaded for a room, open a copy of its object: the original stays resident
  with the state of its first life. Test the way back too, with a guest who has another version of the same mod on.
- A blow of a moveset and what it does on landing can share the same hit. Only a real blow may push other players.
- A moveset must stop while a script of the game drives the player, or he never reaches the point the script waits for and
  the scene hangs. Read the general order word (Spyro 2: +0x20C) and never list missions. Test two players starting the scene
  a moment apart, with buttons pressed throughout.
- Every text of ours needs its Spanish: `core/ui/openpete_language.c` for the engine and `spyro_mp_text.c` for the mod, each
  keyed by the exact English string. Look at the page in both languages, since a longer word shrinks its row or runs into
  the next column. A blank value next to a filled one in the other language is a bug, not a missing translation.
- To refactor the multiplayer without changing it, compile the old and the new tree as one unit each with `-O0 -S`
  and compare them function by function, with the renames applied. Only what was written by hand should differ. Review
  that against the original, then run a pair with the old DLL on one side and the new one on the other.

- Start every new orb or egg challenge from `native/shared/challenge.c`. It already gives the prize to one finisher,
  outlives its starter and restarts for everybody together. The level only says what its player did and applies the
  answers to its actors. If a challenge needs something else, add it there with a case in `tests/challenge_test.c`.
  Skelos Badlands is the example. Leave the other Spyro 2 levels with their own code unless the owner asks.
- Before comparing an old and a new build, check in the log that the scripted hits landed. Eight pairs looked identical
  once because no lizard had died in any of them.
- A simulation that passes at the first try may be testing nothing. Break the code on purpose in each rule and check
  that some test fails. Here half of the breakages went unseen at first, and covering them uncovered real bugs.
- On entering a level, the state of the others can arrive before they are seen. Count whoever writes as present, or
  the newcomer thinks they are alone and takes the prize.

## Owner rules

- Everyone plays in the same world. Any state that matters stays identical on every
  client: NPC dialogue progress, enemies (position, facing, attacks and death),
  Moneybags purchases, doors, lifts and breakables. If a player grabs, throws or moves
  an object, the others see it held and see it land in the same place. Only what a
  player triggers for themselves stays personal: their cutscene, camera and control.
  Running an actor locally is a technique, never a reason to let its result differ.
- Spyro 3 has dragon eggs instead of orbs. Every orb rule in this file applies
  to its eggs too: challenges, reward scenes, teleports, credit and audits.
- For every orb challenge in each new level, evaluate these two behaviours
  separately and include a verdict for each one in the level audit:
  1. The reward scene goes to whoever ends the challenge, not whoever started it.
  2. The challenge continues with its progress when whoever started it dies or
     leaves, while another player is taking part.
  They are independent. A challenge can have both, only one or neither, and a
  reason to skip one does not skip the other. Decide each one yourself. Skip a
  behaviour when the challenge is individual by design, such as speedways and
  personal rides, when another behaviour plays better, or when it needs excessive
  technical debt. Skip the second one when being hit is the failure rule, as in
  Scorch's flag chase. Say which ones you skipped in each challenge and why.
  Skipping either or both does not make the challenge personal. Keep it synced:
  in Scorch only the player who started the chase is targeted, and the others
  still see it.
- When the owner names a level for a polish pass, start with a two-client
  completion audit. Map the route to 100% from the guidebook, native scripts
  and reliable walkthroughs as needed. Cover gems, orbs, talisman where
  applicable, access requirements, Moneybags purchases, doors and exits.
  Check what each action unlocks on both clients, including collision.
- Leave out of level audits whatever already works the same way in every
  level: collecting gems, receiving the talisman, enemy sync, the exit portal
  opening and similar. Audit what the level adds: its orb challenges, scripted
  objects, vehicles, switches and scenes. Mention a universal system only if
  this level breaks it.
- Use isolated host and guest runs. Prefer in-process inputs that exercise
  native triggers. Shorten travel with positioning when needed and record
  skipped steps. Injecting a reward, hit or open door cannot verify the
  interaction that normally produces it. Check guest initiation, concurrent
  actions, retries and late joins where relevant. Compare final totals with
  the expected level totals and verify persistence after re-entry.
- Report blockers first, with reproduction steps, expected and observed
  results per client, then verified objectives and gaps. Separate confirmed
  failures from suspicions. Reserve owner playtesting for specific gaps and
  visual checks. Never claim a full playthrough from isolated simulations.
  For diagnosis requests, report before changing gameplay. For requested
  fixes, rerun the failing cases after the changes.

- When a fix reveals a reusable development lesson, add concise guidance to
  this file for future agents without waiting for the owner to ask. Put
  game-specific addresses, evidence and verification status in the RAM map.
- Rebuild after code changes. Run `bash scripts/dev/build-mod.sh` for the
  multiplayer mod and `bash scripts/dev/build-engine.sh` for engine changes.
  Build both for mod API changes. Add `game` to the engine script when the
  recompiled game code changes.
- The owner handles in-game verification by default. For visual or gameplay
  requests, deliver the build and describe the change. Run brief automated
  checks when they are easy and materially useful. Avoid gameplay navigation
  and repeated inputs. Say which checks you ran.
- Start debugging with logs. If they lack the evidence needed, add targeted,
  opt-in diagnostics so the behavior can be verified from logs in future runs.
  Use read-only RAM inspection when useful. Never take screenshots of the
  owner's running game unless they are strictly necessary to diagnose or
  verify the issue and the evidence cannot be obtained through diagnostics.
- For gameplay logic and desyncs, prefer RAM traces and repeatable in-process
  simulations over navigating by screenshots and repeated inputs. In isolated
  host and guest runs, inject the conditions that trigger the bug, let native
  code process them, then compare both clients before, during and after the
  event. Include relevant edge cases such as death or simultaneous actions.
  Report what was injected, what ran natively and what still needs visual
  verification. Camera state alone cannot confirm framing or rendering.
- Never send OS-level clicks or keystrokes to the game. Use only its
  in-process injection if a scripted check is warranted. The owner authorizes
  stopping open Spyro game processes whenever needed, including to unblock a
  build. Always close them without asking, even mid-game. For other processes,
  stop only those you started.
- Never have more than eight game windows open at once, counting the owner's.
  Queue any further test pairs. Launch test windows with `--ssaa 1`, since
  supersampling is what slows the owner's PC.
- Protect real memory cards and save data. Tests use an isolated copy or fresh
  cards, never the active cards. The owner runs sudo and handles passwords.
- The executable boots straight into the game. Settings belong in the
  in-game menus.
- Commit and push only when asked. When the owner requests both, run
  `git add -A` from the repository root, commit all changes and push the
  current branch directly. Skip preliminary investigation and file selection
  unless the owner explicitly limits the scope. Verify the remote commit.

## Workspace

- `core/` holds the engine. `games/spyro-2/` holds the game glue and RAM map.
  `mods/spyro-mp/` holds the multiplayer source: `native/world/` syncs what every level has,
  `native/levels/` has one file per level and `native/actors/` what several levels share. Never test
  for a level inside `world/`. Add a hook to `LevelModule` (`world/level.h`) and fill it in for that level. The game loads it as its own part from
  `multiplayer/` beside the executable (`mods_builtin_ref` in `core/mods/mod_loader.c`).
  It never appears as a mod to the player.
- `.build/SpyroMP 2/` holds the staged Windows executable, SDK, and multiplayer.
  Build logs go to `.build/SpyroMP 2/logs/`.
- `.local/SpyroMP 2/` holds the owner's disc, cards and local configuration
  backups. The staged build reads its active cards there. Keep non-recreatable
  files out of the build tree. Preserve legacy cards if found.
- `.ignore/` is disposable exchange and scratch space for incoming assets,
  extraction, captures, and test runs. Move anything worth keeping out of it.
  It was emptied on 2026-12-28, so older run paths cited in the RAM map are gone.
  `.local/cleanup-review/` holds material retained from the cleanup for review.
  `PLAN.md` is local and gitignored.
- Update `PLAN.md` as work progresses. Record completed work, verification
  results and any follow-up still pending.
- See [the development reference](scripts/dev/README.md) for WSL setup,
  troubleshooting, and optional in-process tests.
- For an idle virtual pad in scripted runs, start the injection file with
  `1ms pad south 0`. Otherwise the diagnostic pad cycles buttons and axes.

## Reverse engineering

- To identify an actor, match its type, position and controller links on
  both clients, then trace the native update that changes its state. Log
  the actor index, level tick and objective count around a controlled hit.
  A despawn can mean death, escape or cleanup. Confirm which path ran
  before counting a kill. See the Hurricos intro in the Spyro 2 RAM map.

Read `games/<game>/RAM_MAP.md` before reverse engineering or accessing game
memory. Record reusable discoveries there as soon as they are found, with
their provenance and runtime verification status. Correct entries that turn
out wrong. Create a map when a game first needs one.
