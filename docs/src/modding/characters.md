# Characters

A mod can put another character in Spyro's place: a **skin**, or a skin with
its own **moveset**. It works in Spyro 2 with the multiplayer part that ships
with SpyroMP 2. The mod only describes the character. Drawing it, choosing its
animation and handing control back to the game are done for it.

`openpete_character.h` in the SDK is the reference. `mods/crash2`
is a complete one, which reads its model from the player's own disc.

## A skin

Fill an `op_character_t` and export it from the entry point:

```c
#include <openpete_character.h>
#include <openpete_mod_api.h>

int openpete_mod_entry(const openpete_mod_api_t* api, openpete_mod_t* self) {
    op_character_t me = {
        .struct_size = sizeof me, .name = "Example", .scale = 1,
        .n_vertices = N_VERTS, .n_faces = N_FACES, .n_clips = CLIPS,
        .faces = s_faces, .clips = s_clips,
    };
    for (int i = 0; i < OP_CHAR_STATES; ++i) me.clip_of[i] = -1;
    me.clip_of[OP_CHAR_IDLE] = IDLE;
    me.clip_of[OP_CHAR_RUN] = RUN;
    return api->svc_export(self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, &me, sizeof me);
}
```

Set `character = true` in the `[mod]` table of `mod.toml`, with a `description`.
The player turns the mod on in Room Setup, under Mods. Several characters can be
on at once and nobody has to use them: each player chooses Spyro or one of them in
the pause menu, under Character. That page shows `name` and the text in `about` (`about_es` in
Spanish). The host can disable movesets for the whole room, and the character is
then only a skin.

The arrays it points to must stay valid while the mod is enabled.

- Axes: +x forward, +y left, +z up. The ground is z = 0 and the unit is the
  game's. Sitting, Spyro is about 750 units tall. `scale` multiplies every position.
- A clip is one position per vertex and frame. All clips share the faces.
- Faces are triangles, counterclockwise seen from outside, with a colour per
  corner. With a texture, 128 leaves the texel as it is.
- Texture coordinates are texels, not fractions. A texture is at most 256x256.
- Forward positions keep a precision of 2 units, sideways 2 and vertical 4.
  Forward and sideways reach 1024 units from the centre.
- A state without a clip uses the replacement listed in the header. Only
  `OP_CHAR_IDLE` is required.
- The mesh is split into objects of 255 vertices and 128 colours: 16 at most, and
  8 in one clip. Reusing colours keeps the number of parts low.
- A mesh can hold several outfits. Put the vertices that a clip does not show in one
  point: an object whose vertices are all in one point is not stored or drawn, and
  the change to a clip that shows other objects is not blended.

If a table is wrong, the log says why and the player sees Spyro.

`OP_CHAR_HIDE_FLAME` and `OP_CHAR_HIDE_SPARX` remove the flame and Sparx. The
superflame is always drawn, since it is a weapon the player has to aim.

`OP_CHAR_SHOOT`, `OP_CHAR_SHOOT_RUN`, `OP_CHAR_SHOOT_AIR` and
`OP_CHAR_SHOOT_SWIM` show a shot of the superflame, from the moment the button is pressed until their clip ends.

On ice there are `OP_CHAR_ICE`, while the stick is pushed, and
`OP_CHAR_ICE_IDLE`, while he slides or stands. The moveset runs there too.

A moveset that hides cross in the air or square on the ground must stop doing so
while `can_fly` or `can_supercharge` is set. Otherwise the player cannot use the
power-up.

Water, portals and speedways have their own states, from `OP_CHAR_SWIM_IDLE` to
`OP_CHAR_FLIGHT_FLAME`. On the surface the game keeps the feet, not the body, at the
level of the water, so lower those clips. The title screen and the story scenes still
show Spyro.

## A moveset

Point `moves` to an `op_char_moves_t`. A moveset does not replace Spyro's
movement: it sits on top of it. The game still resolves walls, floors, slopes
and scripts, and the moveset changes what goes into that.

- `input` runs when the pad is read. Hide a button from the game, or press
  one for it.
- `tick` runs before the game moves the player. Read the state and change
  `velocity`, `step` or `heading`. Ask for a clip with `clip`, for a native
  action with `set_action` and for a hit with `hit`.
- `stop` runs when the game takes control back. Drop any move in progress.

```c
static void tick(op_char_move_t* m) {
    /* The jump sets its speed on its first tick. */
    if (m->action == 5 && m->action_ticks == 0)
        m->velocity[2] = m->velocity[2] * 135 / 100;
}
```

`tick` and `input` do not run in conversations, scenes, vehicles, water or
menus, nor while the player is hurt, caught or dead.

A hit is one the game already knows, so every enemy and object reacts as it
does to Spyro: `OP_CHAR_HIT_FLAME`, `OP_CHAR_HIT_CHARGE` (metal armour and
strong vases) and `OP_CHAR_HIT_HEADBASH` (only once Moneybags has taught it).
`hit_radius` is measured from the ground below the player. A large enemy keeps
the player about 800 units away from its centre, so test the reach against one.

Hidden buttons are gone in the same tick, so the game never sees the press. Hide
only that tick if it should still see the button held, as for the height of a jump.

During a charge, keep each step above half of the one the game asks for. Below
that, the game takes it for a wall and bounces the player back.

`stick_heading` and `stick` give the direction the player asks for, in any action.
The heading turns with the camera, which swings a lot during a charge: subtract
`camera_heading` to know whether the stick itself moved. The moveset also gets the
bounce off a wall (action 13), so it can replace it.

`hit_landed` says in the next tick that the hit touched an object, so a stomp can
bounce. The game tests a box around each object, so a small radius already reaches
some way beyond its model. Leave circle to the game while `flame_taken` is set.

A move that shows another shape, such as a whirl, goes in the same mesh: put the
vertices that a clip does not show in one point, and set `cut` in the clip so the
change is not smoothed.

## Sounds

`OP_CHAR_MUTE_SPYRO` silences Spyro's own steps, bumps, charge and flame. A
powerup's flame is still heard. To play others, set `shown`: the game calls it in
every tick the character is on screen, in water and speedways too, with the state,
the clip and the frame. Compare them with the last tick and call `sfx_play` when a
foot reaches the ground or a clip begins. Multiply the gain by `volume`, the sound
option of the game. The files go in `assets/sfx/own/`, and
[Sounds](sounds.md) explains them. Most of Spyro's own play at 0.1 to 0.7.

## A character from another disc

Never put another game's model, textures or sounds in a mod. Ship the code that reads
them from the player's own image, as `mods/crash2` does:

- Look for the image in the folder of the one the game booted (`disc_path`), and tell
  it apart by the serial of its executable, not by its file name.
- Keep the result in `data_dir`, so it is read only once. Sounds go in `data/sfx/`, where
  `sfx_play` looks when `assets/sfx/own/` has no file with that name.
- If the disc is not there, export the character with `needs` and `needs_es`, and no mesh. The
  Character page shows that text, and nobody can choose it.

The mods in `mods/bundled.txt` ship in the game's `mods/` folder. `package-dist.sh` leaves
their `data/` out and refuses any file that is not source or text.

## Testing

`SPYRO_MP_CHARACTER=<mod id>` chooses the character without the menu.
`SPYRO_MP_CHAR_LOG=1` prints the action, state, clip and speeds of each tick.
From the repository, `scripts/dev/run.sh` copies the mods in `RUN_MODS` into an
isolated run:

```bash
SPYRO_MP_CHARACTER=crash2 RUN_MODS=mods/crash2 RUN_ARGS="--skip-to-level glimmer" \
  bash scripts/dev/run.sh 60
```

## Playing online

In a room everyone uses the mods the host has on, and no others. A guest who lacks one
downloads it from the host before entering. It goes to `mods-cache/`, beside the mods
folder, and the guest's own mods come back when they leave. The guest is asked first,
since a mod is a program.

The download holds the whole folder of the mod except `data/`, so nothing read from a
disc is sent. With `src/` it also carries your compiled object, because most
players have no compiler. Whoever lacks the disc a character needs sees Spyro instead.

A blow with a `hit_radius` of 200 or more also pushes other players, if the host
allows it. Smaller ones are for what the character steps on.
