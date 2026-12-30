/**
 * @file openpete_character.h
 * @brief A playable character from a mod: a skin, with or without a moveset.
 *
 * The mod fills an op_character_t and exports it from its entry point:
 *
 *     static const op_character_t me = { .struct_size = sizeof me, ... };
 *     return api->svc_export(self, OP_CHARACTER_SERVICE, OP_CHARACTER_MAJOR, &me, sizeof me);
 *
 * Each player chooses in the pause menu, under Character: Spyro, or a character
 * of a mod that is on. The game draws the chosen one in Spyro's place and goes
 * back to Spyro when its mod is turned off. Spyro keeps running underneath: his
 * actions, collision and scripts stay, so every level works the same. A
 * character with no `moves` is a skin. Spyro 2 only.
 *
 * Everything the table points to (mesh, frames, pixels, functions) belongs to
 * the mod and must stay valid and unchanged while it is loaded.
 *
 * Model space: +x forward, +y left, +z up, in game units after `scale`, with
 * the ground at z = 0. Sitting, Spyro is about 750 units tall. A model may reach 1023
 * units forward, back and to each side; positions are kept in steps of 2 to 4
 * units, finer for a small model.
 */
#ifndef OPENPETE_CHARACTER_H
#define OPENPETE_CHARACTER_H

#include <stdint.h>

#define OP_CHARACTER_SERVICE "openpete.character"
#define OP_CHARACTER_MAJOR   1u

#define OP_CHAR_MAX_VERTICES 4000
#define OP_CHAR_MAX_TEXTURES 32
#define OP_CHAR_MAX_CLIPS    255
#define OP_CHAR_MAX_FRAMES   255

/** What the player is doing, in the terms a model needs. */
typedef enum op_char_state {
    OP_CHAR_IDLE,         /**< the only one that needs a clip */
    OP_CHAR_WALK,         /**< without a clip: run */
    OP_CHAR_RUN,          /**< idle */
    OP_CHAR_SKID,         /**< stopping or turning; idle */
    OP_CHAR_JUMP,         /**< going up; idle */
    OP_CHAR_FALL,         /**< jump */
    OP_CHAR_GLIDE,        /**< fall */
    OP_CHAR_HOVER,        /**< the flap that ends a glide; jump */
    OP_CHAR_CHARGE,       /**< run */
    OP_CHAR_CHARGE_JUMP,  /**< charging in the air; jump */
    OP_CHAR_SUPERCHARGE,  /**< charge */
    OP_CHAR_HEADBASH,     /**< fall */
    OP_CHAR_FLAME,        /**< breathing fire while standing; idle */
    OP_CHAR_BONK,         /**< bouncing off a wall; hurt */
    OP_CHAR_HURT,         /**< fall */
    OP_CHAR_DEATH,        /**< hurt */
    OP_CHAR_CLIMB,        /**< walk */
    OP_CHAR_SWIM_IDLE,    /**< still, in water; swim */
    OP_CHAR_SWIM,         /**< glide */
    OP_CHAR_SWIM_CHARGE,  /**< swim */
    OP_CHAR_DIVE_IDLE,    /**< still, under water; still in water */
    OP_CHAR_DIVE,         /**< under water; swim */
    OP_CHAR_SWIM_FLAME,   /**< breathing fire on the surface of the water; flame if it has a clip, or still in water */
    OP_CHAR_DIVE_FLAME,   /**< breathing fire under water; flame if it has a clip, or still under water */
    OP_CHAR_FLY,          /**< through a portal, while a level loads; glide */
    OP_CHAR_FLIGHT,       /**< a speedway or the superflight; glide */
    OP_CHAR_FLIGHT_FLAME, /**< breathing fire there; flight */
    /* A shot of the superflame, from its start until its clip ends. The clip plays once for each shot. */
    OP_CHAR_SHOOT,        /**< standing; flame */
    OP_CHAR_SHOOT_RUN,    /**< walking or running; run */
    OP_CHAR_SHOOT_AIR,    /**< in the air; jump */
    OP_CHAR_SHOOT_SWIM,   /**< in water; still under water */
    OP_CHAR_ICE,          /**< on ice, pushing with the stick; walk */
    OP_CHAR_ICE_IDLE,     /**< on ice, still or sliding along; idle */
    OP_CHAR_STATES
} op_char_state_t;

/** One corner of a triangle. */
typedef struct op_char_corner {
    uint16_t vertex;
    uint8_t  u, v;          /**< texel in the texture */
    uint8_t  r, g, b;       /**< 128 leaves a texture as it is */
} op_char_corner_t;

/** One triangle, its corners counterclockwise seen from outside. */
typedef struct op_char_face {
    op_char_corner_t corner[3];
    int16_t texture;        /**< index in op_character_t::textures, or -1 for plain colours */
    uint8_t two_sided;
} op_char_face_t;

typedef struct op_char_texture {
    const void* rgba;       /**< w * h pixels of 4 bytes, rows top to bottom */
    uint16_t w, h;          /**< 1 to 256 */
} op_char_texture_t;

/** An animation: the position of every vertex in each of its frames. */
typedef struct op_char_clip {
    const float (*positions)[3];  /**< n_frames * n_vertices */
    uint16_t n_frames;
    uint8_t  loop;                /**< 0 holds the last frame */
    uint8_t  cut;                 /**< 1: no smooth change into or out of it, for a clip that swaps parts of the mesh */
    float    fps;
} op_char_clip_t;

/** Buttons, held = 1. */
enum {
    OP_CHAR_BTN_UP = 0x0010, OP_CHAR_BTN_RIGHT = 0x0020, OP_CHAR_BTN_DOWN = 0x0040, OP_CHAR_BTN_LEFT = 0x0080,
    OP_CHAR_BTN_L1 = 0x0400, OP_CHAR_BTN_R1 = 0x0800, OP_CHAR_BTN_TRIANGLE = 0x1000, OP_CHAR_BTN_CIRCLE = 0x2000,
    OP_CHAR_BTN_CROSS = 0x4000, OP_CHAR_BTN_SQUARE = 0x8000
};

/** What a hit counts as. The game decides what each one breaks. */
typedef enum op_char_hit {
    OP_CHAR_HIT_NONE,
    OP_CHAR_HIT_FLAME,
    OP_CHAR_HIT_CHARGE,     /**< also breaks what only a charge breaks */
    OP_CHAR_HIT_HEADBASH    /**< nothing happens until Moneybags has taught the headbash */
} op_char_hit_t;

/** One tick of movement. The mod changes what it wants to change. */
typedef struct op_char_move {
    uint32_t struct_size;
    /* What the game says. */
    op_char_state_t state;
    uint32_t action;        /**< the game's own action number */
    uint32_t action_ticks;  /**< ticks in that action; 0 in its first */
    float    seconds;       /**< length of this tick */
    uint32_t held, pressed; /**< OP_CHAR_BTN_*, before anything the mod hides */
    int      on_ground;
    int32_t  position[3];
    int32_t  stick_heading; /**< where the stick or the d-pad points, 0 to 4095 like heading */
    int32_t  stick;         /**< how far, 0 at rest to 127 */
    int32_t  camera_heading; /**< stick_heading turns with it even if the stick is still */
    int      can_swim, can_climb, can_headbash;  /**< taught by Moneybags */
    int      flame_taken;   /**< circle has another use now: spitting what he carries, or the superflame */
    int      can_fly;       /**< he has the superflight: cross in the air starts it, if the game sees it */
    int      can_supercharge; /**< he has the supercharge: square starts it, if the game sees it */
    int      hit_landed;    /**< the hit of the last tick touched an object it had not marked yet, gems and Sparx aside */
    /* What the mod may change. */
    int32_t  velocity[3];   /**< units per tick * 64, kept from tick to tick by the game's own physics */
    int32_t  step[3];       /**< how far this tick moves, units * 64; walls and floors still stop it */
    int32_t  heading;       /**< 0 to 4095, counterclockwise from +x */
    /* What the mod may ask for. */
    int      set_action;    /**< an action of the game to start, -1 = none */
    int      clip;          /**< clip to show instead of the state's, -1 = none */
    op_char_hit_t hit;      /**< a hit during this tick */
    float    hit_radius;    /**< in game units */
    float    hit_offset[3]; /**< its centre from the player's feet: forward, left, up */
} op_char_move_t;

/**
 * The moveset. The game asks it only while the player moves freely: not in a
 * dialogue, a scene, water, a vehicle, a speedway or a power-up, and not while
 * hurt, dead or held by an enemy. All of it runs in tick context.
 */
typedef struct op_char_moves {
    uint32_t struct_size;
    /** Before the game reads the pad. Buttons to hide from it, and to press for it. May be NULL. */
    void (*input)(const op_char_move_t* now, uint32_t* hide, uint32_t* press);
    /** Before the game moves the player and checks collisions. */
    void (*tick)(op_char_move_t* move);
    /** The game took control back: drop any move in progress. Not called when the mod itself is disabled. May be NULL. */
    void (*stop)(void);
} op_char_moves_t;

/** What the character shows in this tick. */
typedef struct op_char_shown {
    uint32_t struct_size;
    op_char_state_t state;
    int      clip, frame;           /**< the clip on screen, the moveset's if it asked for one */
    float    seconds;               /**< length of this tick */
    int      on_ground;
    float    volume;                /**< the sound option of the game, 0 to 1 */
} op_char_shown_t;

enum {
    OP_CHAR_HIDE_FLAME = 1u << 0,   /**< the flame still burns, but neither it nor its smoke is drawn */
    OP_CHAR_HIDE_SPARX = 1u << 1,   /**< for the player who uses the character */
    OP_CHAR_MUTE_SPYRO = 1u << 2    /**< Spyro's steps, bumps, charge and flame make no sound; a powerup's shot still does */
};

typedef struct op_character {
    uint32_t struct_size;
    uint32_t flags;                 /**< OP_CHAR_HIDE_* */
    const char* name;
    float scale;                    /**< from the units of the clips to game units */
    uint32_t n_vertices, n_faces, n_textures, n_clips;
    const op_char_face_t* faces;
    const op_char_texture_t* textures;
    const op_char_clip_t* clips;
    int16_t clip_of[OP_CHAR_STATES]; /**< a clip for each state, or -1 for its replacement (see op_char_state_t) */
    const op_char_moves_t* moves;   /**< NULL for a skin */
    const char* about;              /**< a sentence or two for the Character page, may be NULL */
    const char* about_es;           /**< the same in Spanish, NULL to show `about` */
    /** Every tick the character is on screen, with or without a moveset: the place for its
     * sounds (openpete_mod_api::sfx_play). Tick context. May be NULL. */
    void (*shown)(const op_char_shown_t* now);
    /** What the player has to do first, such as adding a disc. While it is set the character is
     * listed with this text and nobody can wear it, so the mesh and the clips may be empty. */
    const char* needs;
    const char* needs_es;           /**< the same in Spanish, NULL to show `needs` */
} op_character_t;

#endif
