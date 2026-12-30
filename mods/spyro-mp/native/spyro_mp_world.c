/* Spyro 2 multiplayer - shared world (phase 3, prototype): level objects.
 *
 * Modelled on sm64coopdx: every player runs the game's own AI for every
 * object ("moby"), and for each object the player closest to it is its owner.
 * Ten times a second the owner sends the object's state to the others, who
 * overwrite their copy. Ownership is worked out by everyone from the players'
 * positions, so it needs no messages of its own.
 *
 * An object's state is its 0x58-byte moby (except the pointer at +0, the same
 * everywhere) plus the block that pointer leads to (its AI data). The block's
 * size is not known per type: it is taken as the distance to the next moby's
 * block (capped at kAiMax). Both players loaded the same level the same way,
 * so the mobys, their blocks and the pointers in them are at the same
 * addresses on both sides.
 *
 * Only objects that changed since we last sent them, near us, are sent.
 * Decorations of type 200 and Sparx (0x78) are skipped (every player has
 * their own Sparx).
 *
 * Gems (type 1) are not streamed: when one is picked up (byte +0x48 goes
 * from 1 to 0xFD), message 'G' says so, and the receiver
 * moves that gem onto its own Spyro, so its game picks it up the normal way
 * (counter, collected flag, sound, HUD). Each gem is announced once.
 *   u8 'G', u8 0, u16 level, u32 moby array address, u16 index
 *
 * Message (SPYRO_MP_MSG_MAX bytes at most):
 *   u8 'W', u8 count, u16 level, u32 moby array address,
 *   count x (u16 index, u16 ai bytes | 0x8000 when gone, 0x58 moby bytes,
 *            ai bytes)
 * While an object is "gone" its +0 holds no AI pointer (0x9FA0 seen) and the
 * receiver writes that value too; otherwise +0 is left alone. This state is
 * not final: an enemy hit this way had its AI pointer back about a second
 * later. So a receiver follows the owner both ways, gone and back: freezing
 * a copied gone state (ignoring later updates) left the game unable to pick
 * up gems.
 *
 * Despawned objects. The game removes a moby with Despawn (0x8004132C):
 * unlinks it from its bucket list (head [0x80067174] + 4 * (s16)+0x34, next
 * pointer at +4) and sets byte +0x48 to 0xFD (-3). A despawned moby is not
 * streamed. When one of ours despawns (not a gem: gems use 'G'), message
 *   u8 'D', u8 n, u16 level, u32 moby array address, n x u16 index
 * tells the others, who despawn it the same way (despawn_local). A gem
 * container is removed by the drop or pickup path so its gem can appear.
 * A killed
 * enemy also goes through MarkCollected (0x8004C3D4): its index bit in the
 * level's collected bits (0x80067190) and += (byte +0x53 & 0x7F) on the
 * counter at 0x80066FB0 (the HUD shows it); despawn_local does that too.
 *
 * Level handover: a player who comes into a level others are in must get
 * what they already did there. Every W_SUMMARY frames each player sends
 *   u8 'L', u8 0, u16 level, u32 moby array address, u16 count,
 *   gems bitmap, despawned bitmap (count bits each)
 * and a receiver picks up the gems it still has (as for 'G') and despawns
 * the objects it still has.
 *
 * Progress (any level, as long as we are in gameplay): every W_PROGRESS
 * frames each player sends what it has, and receivers merge it in, so the
 * host's save gets what a joiner earns elsewhere (addresses from cheat code
 * lists, see RAM_MAP.md):
 *   u8 'P', u8 speedway victories, u16 0, 32 x u32 gems of level n (0x8006AC04 + 4n),
 *   32 bytes orbs of level n (bit flags, 0x80069FD0 + n),
 *   32 bytes talisman of level n (0x8006B264 + n),
 *   37 x u16 Moneybags paid flags (see merge_payments)
 * Gems per level take the larger value and the total (0x800670CC) goes up by
 * the same amount, except for the level we are in (n = [0x80066F54]: its
 * gems are merged by collected moby, including the durable 'B' summary);
 * orb flags are OR'ed and the orb total (0x8006702C) goes up
 * by the new bits; talismans are OR'ed.
 *
 * Sunny Beach pressure plates run locally on every client.
 * Each player reports the plates its own Spyro stands on, on change and
 * every W_PLATE_REFRESH frames while pressing:
 *   u8 'X', u8 plate mask (temporary first, then doors 0..2), u16 level, u32 moby array address
 * 'U' carries permanent turtle latches separately, including on late join.
 * Receivers hold those plates down natively (plate_tick).
 *
 * A superflame shot (type 0x1E3) is a dynamic moby. Its spawn is announced
 * once and replicated through the level's spawn function (shot_receive):
 *   u8 'F', u8 0, u16 level, u32 moby array address, 3 x s32 position,
 *   moby +0x44 word (angles), AI words +0 and +4 (velocity, lifetime)
 * The copies do no damage. Whoever fired says what the shot hit ('h', see
 * hit_tick) and owns those objects for W_HIT_HOLD frames.
 *
 * Debug server: {"cmd":"mod_cmd","name":"world","args":"status"}
 * Tests with a second instance (no debug server): SPYRO_MP_WORLD_LOG=<file>
 * appends the status and the positions of the objects listed in
 * SPYRO_MP_WORLD_WATCH (comma-separated indexes) once a second; in that
 * test mode it also obeys "world tp <x> <y> <z>" sent from another instance
 * (message 'T': puts our Spyro there).
 */
#include "mod_plugins.h"
#include "spyro_mp_net.h"
#include "spyro_mp_text.h"
#include <psx_runtime.h>

#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define W_DEMO_ADDR   0x80067024u
#define W_LEVEL_ADDR  0x80066F90u  /* current level id */
#define W_LEVEL_PORTAL  0x40A   /* in the homeworlds */
#define W_RETURN_PORTAL 0x1AA   /* rises with the talisman */
#define W_GLIMMER     11u
#define W_GLIMMER_LEVEL_INDEX 1
#define W_GLIMMER_ZOE 0x110u
#define W_GLIMMER_TUTORIAL_ZOE 27
#define W_GLIMMER_CUTTER 0x1CCu
#define W_GLIMMER_LAMP 0x21Cu
#define W_GLIMMER_LAMP_LIGHT 0x22Cu
#define W_GLIMMER_GEM_ORBIT 0x230u
#define W_GLIMMER_GEM_PARTICLE 0x231u
#define W_GLIMMER_LAMP_TIMER 0x40Bu
#define W_GLIMMER_BIG_GEM 0x40Cu
#define W_GLIMMER_LIZARD 0x22Fu
#define W_GLIMMER_ROCK 0x23Du
#define W_GLIMMER_LIZARD_MARKER 0x23Eu
#define W_GLIMMER_MOLE 0x242u
#define W_GLIMMER_MOLE_INDEX 37u
#define W_GLIMMER_STEPS      6u
#define W_GLIMMER_MSG        'Q'
/* The mole code reads and writes its AI up to +0x56 (u16), so its block is at
 * least 0x58 bytes. scan() can give it 0 (it is the last block of the fixed
 * array), so the snapshot uses this fixed size. */
#define W_GLIMMER_AI_BYTES   0x58u
#define W_GLIMMER_HELD_ROCK  0x8006A15Cu
#define W_GLIMMER_CONTEXT    0x80066F30u
#define W_GLIMMER_HUD        0x80066FECu
#define W_COLOSSUS    13u
#define W_PROFESSOR 24
#define W_PROFESSOR_TYPE 0x193u
#define W_STATUE_TYPE 0x1E4u
#define W_STATUE_GHOST 71
#define W_STATUE_ALL 0x3FFu
#define W_STATUE_HUD 0x80067088u
#define W_COLOSSUS_MODE 0x80066F30u
#define W_YETI_TYPE   0x11Au
#define W_YETI_DEFEATED 0x80066F44u
#define W_YETI_TERRAIN 2u
#define W_COLOSSUS_MONK 0x10Fu
#define W_BULL        0x118u  /* +0x08 = 0 while it squashes Spyro */
#define W_MARSH_BRUTE 0x1F2u  /* Mystic Marsh; +0x49 = 2 while it squashes Spyro */
#define W_HOCKEY_OPPONENT 0x113u
#define W_HOCKEY_GOALIE 0x117u
#define W_HOCKEY_PUCK  0x153u
#define W_HURRICOS    21u
#define W_DIODE_TYPE  0x38u
#define W_DIODE_PHASE 0x44u   /* word in the AI block */
#define W_DIODE_PLACING 2u
#define W_DIODE_COUNT 0x80066F50u
/* Fixed NTSC-U pickup IDs. Two pairs can each serve either of two sockets. */
static const unsigned diode_ids[6] = {163, 164, 166, 167, 197, 210};
#define W_HURRICOS_SWITCHES 0x800671C0u
static uint8_t s_diodes, s_sockets, s_fan_buttons;
static const uint8_t h_balls[] = {178,179,182,183,184,185,186,191};
static const uint8_t h_posts[] = {180,188,189,190,192,193,194,195};
static const uint16_t h_thieves[] = {238,245,247,249,250,251,252,253,256,258};
static int h_reward_player(void);
#define W_AQUARIA     22u
#define W_WATER_SWITCH 0x141u
#define W_SUBMARINE 0xA0u
#define W_SUBMARINE_MONEYBAGS 0x149u
#define W_HUNTER_MANTA 0xACu
#define W_MANTA_HUNTER 0x14Eu
#define W_MANTA_TARGET 0x152u
#define W_AQUARIA_BARRIER 0x1C2u
#define W_AQUARIA_KING 0xA4u
#define W_AQUARIA_SEAHORSE 0xA1u
#define W_MOVE_VOLUME 0x8003C310u
#define W_ENABLE_VOLUME 0x800238DCu
#define W_VOLUME_GROUPS 0x800670D4u
#define W_VOLUME_COUNT  0x80067124u
#define W_COLLISION_MESHES 0x800673D4u
#define W_VOLUME_MAX 256u
#define W_AQUARIA_FIRST_FILL 9u
#define W_AQUARIA_SECOND_FILL 10u
#define W_AQUARIA_THIRD_FILL 11u
#define W_AQUARIA_FINAL_FLOOD 4u
#define W_AQUARIA_FLOOD_CEILING 32768
#define W_AQUARIA_DOCK_SURFACE 14336
#define W_AQUARIA_SWITCH_MASK 0x07u
#define W_LEVEL_EVENT_BYTES 8
#define W_GROUND_PROBE 0x8003EE84u
#define W_SWIM_PROBE_RETURN 0x8002D07Cu
#define W_PROBE_RESULTS 0x8006AB70u
#define W_PROBE_HIT_WATER 0x8006ABA4u
#define W_SWIM_PROBE_EXTRA_HEIGHT (0x1000u - 0x264u)
#define W_SWIM_PROBE_DEEP_EXTRA_HEIGHT (0x1C00u - 0x264u)
#define W_AQUARIA_SWIM_ENTRY 0x8001F524u
#define W_AQUARIA_SWIM_ENTRY_RETURN 0x8007BB14u
#define W_WATER_ROOM_MARGIN 0x400
#define W_SET_ACTION 0x800351D8u
#define W_SWIM_UNDERWATER 0x29u
#define W_FALL_ACTION 6u
#define W_SWIM_PURCHASE 0x80064682u
#define W_SUNNY       23u
#define W_OCEAN       25u
#define W_METRO       35u
#define W_ICY         45u
#define W_CANYON      55u

static int speedway_level(unsigned level) {
    return level == W_OCEAN || level == W_METRO || level == W_ICY || level == W_CANYON;
}
#define W_PLATE_TYPE  0xBCu        /* Sunny Beach pressure plate */
#define W_MAX_PLATES  8
#define W_PLATE_HOLD  8            /* plate AI +0x14 release delay while a remote player presses */
#define W_PLATE_EXPIRE 30          /* frames a remote press lasts without a refresh */
#define W_PLATE_REFRESH 6
#define W_SHOT_TYPE   0x1E3u       /* superflame shot, spawned by 0x80030758 */
#define W_SHOT_LEN    32
#define W_BUBBLE_TYPE 0x1F8u
#define W_BUBBLE_LEN  44
#define W_FIREBALL_TYPE 0x2C2u     /* what Spyro spits with a power of the last fight */
#define W_FIREBALL_LEN  40
#define W_SPYRO_GROUND 0x8006A134u /* g_Spyro + 0x144: moby the local Spyro stands on */
#define W_SPYRO_ADDR  0x80069FF0u  /* Spyro x,y,z (s32) */
#define W_MOBYS_PTR   0x80066F14u  /* pointer to the level's moby array */
#define W_MOBY        0x58
#define W_IDOL_FISH   0x19Fu
#define W_FISH_AI     0x30u
#define W_IDOL_FLAGS  0x8006ABF8u
#define W_MOUTH       224
#define W_FOREMAN     267
#define W_MAX_MOBYS   512
#define W_GLACIER 32
#define W_SKELOS 31
#define W_BREEZE 33
#define W_ZEPHYR 34
#define W_SCORCH 41
#define W_SHADY 42
#define W_MARSH 51
#define W_ROBOTICA 61
#define W_METROPOLIS 62
#define W_CLOUD_TEMPLES 52
#define W_DRAGON_SHORES 65
#define W_GULP 46
#define W_GULP_SPAWN 0x8007A9A0u
#define W_RIPTO 66
#define W_MAGMA 43
#define W_FRACTURE 44
static int skelos_local(int i, uint32_t type);
static int skelos_lizard(int i);
static int skelos_stale(int i);
static int skelos_share(int i);
static int skelos_asleep(int i);
static void skelos_drop_mound(uint32_t ai);
static int skelos_started(uint32_t m);
static int skelos_count(CPUState* cpu);
static int breeze_local(int i, uint32_t type);
static int breeze_mine(int i);
static int zephyr_local(int i, uint32_t type);
static int scorch_local(int i, uint32_t type);
static int fracture_local(int i, uint32_t type);
static int magma_local(int i, uint32_t type);
static int gulp_local(int i, uint32_t type);
static void gulp_spawn(CPUState* cpu);
static void gulp_despawn(CPUState* cpu);
static int ripto_active(void);
static int ripto_local(int i, uint32_t type);
static void ripto_spawn(CPUState* cpu);
static int shady_local(int i, uint32_t type);
static int cloud_active(void);
static int cloud_local(int i, uint32_t type);
static int cloud_held(int i);
static int marsh_active(void);
static int marsh_local(int i, uint32_t type);
static int marsh_held(int i);
static int robo_local(int i, uint32_t type);
static int robo_held(int i);
static int metro_local(int i, uint32_t type);
static int metro_held(int i);
static void metro_distance(CPUState* cpu);
static int metro_counts(int i);
static int metro_ai_len(uint32_t type, int len);
static int balls_local(uint32_t type);
static int magma_camera(const CPUState* cpu);
#define W_AI_MAX      256          /* bytes of AI block sent at most */
#define W_SYNC_DIST   16000        /* we send only objects this close to us */
#define W_HIT_HOLD    120          /* frames an object follows whoever shot it */
#define W_EVERY       6            /* frames between sends (60 Hz / 6 = 10 Hz) */
#define W_RESEND      30           /* resend an unchanged object after this many sends */
#define W_SUMMARY     120          /* frames between level summaries (2 s) */
#define W_PROGRESS    60           /* frames between progress messages (1 s) */
#define W_LEVELS      32
#define W_LEVEL_INDEX 0x80066F54u  /* n of the current level */
#define W_LEVEL_IDS   0x80064994u
#define W_LEVEL_GEMS  0x8006AC04u  /* + 4n: gems of level n */
#define W_TOTAL_GEMS  0x800670CCu
#define W_GEM_VALUES  0x80064428u  /* 1, 2, 5, 10, 25 by colour */
#define W_GEM_BYTES   32
#define W_GEM_KEYS    (8 * W_GEM_BYTES)
#define W_GEM_BITS    0x8006AC84u  /* + W_GEM_BYTES * n */
#define W_NO_COLOUR   UINT8_MAX
#define W_DROP_LEN    (8 + W_GEM_BYTES)
#define W_LEVEL_ORBS  0x80069FD0u  /* + n: orb flags of level n */
#define W_TOTAL_ORBS  0x8006702Cu  /* byte */
#define W_TALISMANS   0x8006B264u  /* + n: 1 = talisman of level n */
#define W_TALISMAN_LEVEL 0x800648F4u  /* + n: nonzero = level n has a talisman */
#define W_TOTAL_TALISMANS 0x80067108u  /* word; Elora opens Gulp's door at exactly 14 */
#define W_PROGRESS_LEN (4 + 4 * W_LEVELS + 2 * W_LEVELS + 2 * 37)   /* + Moneybags flags (W_PAYMENTS) */

static uint32_t s_base;           /* moby array of the current level, 0 = none */
static int s_count;
static uint16_t s_level;
static uint16_t s_ai_len[W_MAX_MOBYS];
static uint32_t s_ai_ptr[W_MAX_MOBYS];   /* its AI block when the level was set up */
static uint32_t s_sent_hash[W_MAX_MOBYS];
static uint8_t s_sent_age[W_MAX_MOBYS];
static unsigned s_sum_sent, s_sum_recv, s_sum_gems;
static uint8_t s_desp_done[W_MAX_MOBYS];  /* despawned here or told; announced */
static unsigned s_desp_sent, s_desp_applied;
static uint8_t s_gem_done[W_MAX_MOBYS];   /* gem picked up here or announced */
static uint8_t s_gem_colour[W_GEM_KEYS]; /* fixed loose gems and gem-bearing containers */
static uint8_t s_gem_counted[W_GEM_KEYS]; /* picked by someone else since the level loaded */
static uint8_t s_drop_pending[W_GEM_BYTES], s_drop_sent[W_GEM_BYTES];
static unsigned s_drop_spawned;
static unsigned s_frame;
static uint32_t s_manual_talk;
static void on_talk_check(CPUState* cpu);
static void sunny_count(CPUState* cpu);
static int sunny_yield(int dying);
static void sunny_repeat(void);
static void shot_damage(CPUState* cpu);
static const uint8_t sunny_boxes[] = {9,12,13,14,34,37,38};
static struct {
    unsigned mask, rank, winner, complete;
    unsigned remote, until, round, seq, active, sent, camera;
    uint32_t mirrors[13];
    unsigned ids[13], hit[13], last_hit[SPYRO_MP_MAX_PLAYERS];
    uint8_t states[13];
    unsigned phase, cursor, wait, spawn; /* chef's schedule in the round we follow */
    unsigned arena, present;             /* slots around the pot, and in the level */
    unsigned heir, repeat;               /* slot + 1 we handed the round to; copies of that left to send */
    uint8_t handover[1200];
    int handover_len;
} beach;
static unsigned s_gems_sent, s_gems_recv;
static unsigned s_stat_sent, s_stat_recv, s_stat_applied, s_gone_sent, s_gone_recv, s_gone_applied;
static uint16_t s_sent_n[W_MAX_MOBYS], s_applied_n[W_MAX_MOBYS], s_kept_n[W_MAX_MOBYS];
static int s_setup;                       /* s_count .. s_setup: spawned at level setup */
static uint16_t s_setup_type[W_MAX_MOBYS];
static unsigned s_applied_at[W_MAX_MOBYS];   /* s_frame of the last update applied from another player */
static CPUState* s_cpu;                    /* this tick's, for game calls */
/* Sunny Beach plates run locally. Each client reports the plates its own
 * Spyro stands on; a remote press holds the receiver's native plate down. */
static int s_plate_n;
static uint16_t s_plate_idx[W_MAX_PLATES];
static uint8_t s_plate_bit[W_MAX_PLATES];
static uint8_t s_plate_permanent, s_plate_latched;
static unsigned s_plate_tick;
static uint32_t s_plate_anims;             /* terrain animation ids driven by plates */
static uint8_t s_plate_sent;
static uint8_t s_plate_from[SPYRO_MP_MAX_PLAYERS];
static unsigned s_plate_until[SPYRO_MP_MAX_PLAYERS];
static uint8_t s_shot_seen[W_MAX_MOBYS];  /* superflame shot: 1 ours and announced, 2 the copy of another player's */
static struct {
    unsigned until, sent;       /* frame it ends, and the one we last told the others */
    uint8_t slot, turn, news;   /* who holds it; the higher turn hit it later */
} s_hit[W_MAX_MOBYS];           /* objects held by whoever hit them with a superflame shot */
static unsigned s_shot_sent, s_shot_recv;
static uint32_t s_volume_offset;           /* guest Vec3 passed to the volume mover */
static uint8_t s_water_finished, s_water_applied;
static uint8_t s_yeti_finished, s_yeti_playing;
static unsigned s_yeti_remote_until;
static void yeti_room_check(CPUState* cpu);
static void speedway_result_label(CPUState* cpu);
static struct {
    uint16_t mask;
    uint8_t started, rank, finisher;
    unsigned completed_at;
} s_statues;
static uint8_t s_local_actor[W_MAX_MOBYS];
/* Glimmer's mole challenge runs locally on every client; only its progress
 * (lizard step + route waypoint) is shared, by snapshot. */
static struct {
    uint8_t  finished;            /* someone reached step 6 */
    uint8_t  winner;              /* we reached step 6 natively */
    uint8_t  last_step;
    uint8_t  last_state;          /* settle tracking */
    int32_t  last_x, last_y, last_z;
    uint16_t last_wp;
    uint16_t still_frames;
    int walker;                 /* slot + 1 of whoever leads the walk that we copy */
} s_glimmer;
static uint32_t s_water_level_tick;
static uint32_t s_water_surface_ai[2];
static void on_water_probe(CPUState* cpu);
static void on_aquaria_swim_entry(CPUState* cpu);
static void sharks_update(CPUState* cpu);   /* spyro_mp_shark.h */
static int32_t aquaria_water_plane(void);

static openpete_mod_t* s_self;
static void idol_controller(CPUState* cpu);
static void idol_camera(CPUState* cpu);
static int s_local_finish;
static unsigned s_dancers;
static uint8_t s_remote_break[W_MAX_MOBYS];
static struct {
    uint32_t fish_dialog, tile, reward_npc;
    uint32_t jump_slot;
    unsigned stages, active, last_sync, leader, last_owner;
    int school;
    unsigned swallowed[W_MAX_MOBYS];
    unsigned hit_tick, hit_index;
    uint8_t final_throw;
    unsigned last_hit[SPYRO_MP_MAX_PLAYERS];
    unsigned yellow, fish, sequence, tile_tick, reward_tick;
    unsigned launched[W_MAX_MOBYS];
    unsigned gates;
    unsigned captive, freed;   /* bits 0-4: workers 204-208, see idol_free_workers */
} s_puzzle;
static void idol_action(CPUState* cpu);
static void idol_sequence_camera(CPUState* cpu);
static void h_update_actors(CPUState* cpu);
static void crush_spawn(CPUState* cpu);
static void cloud_spawn(CPUState* cpu);
static int shots_init(openpete_mod_t* self);
#define W_CLOUD_SPAWN 0x8007EB90u
#define W_CRUSH 26
#define W_CRUSH_SPAWN 0x800773A8u
#define W_SPAWN_FN_PTR  0x800670B4u
#define W_SPAWN_NEXT    0x80066FD4u
#define W_SPAWN_LIMIT   0x80066FB4u

int spyro_mp_world_init(openpete_mod_t* self) {
    s_self = self;
    if (g_mp_api->override_ovl(self, 13u, W_CRUSH_SPAWN, crush_spawn) != 0) return -1;
    if (g_mp_api->override_ovl(self, 28u, W_CLOUD_SPAWN, cloud_spawn) != 0) return -1;
    if (shots_init(self) != 0) return -1;
    if (g_mp_api->override_ovl(self, 25u, W_GULP_SPAWN, gulp_spawn) != 0 ||
        g_mp_api->override_addr(self, 0x8004132Cu, gulp_despawn) != 0) return -1;
    if (g_mp_api->override_ovl(self, 33u, 0x800881B0u, ripto_spawn) != 0) return -1;
    if (g_mp_api->override_addr(self, 0x8004D984u, speedway_result_label) != 0) return -1;
    if (g_mp_api->override_ovl(self, 10u, 0x800707C8u, sharks_update) != 0) return -1;
    if (g_mp_api->override_ovl(self, 9u, 0x8006F7A8u, h_update_actors) != 0) return -1;
    if (g_mp_api->override_addr(self, 0x8003873Cu, yeti_room_check) != 0) return -1;
    if (g_mp_api->override_addr(self, 0x8003A98Cu, on_talk_check) != 0) return -1;
    if (g_mp_api->override_addr(self, 0x80039218u, sunny_count) != 0 ||
        g_mp_api->override_addr(self, 0x8004055Cu, shot_damage) != 0 ||
        g_mp_api->override_addr(self, 0x8003DC64u, shot_damage) != 0) return -1;
    if (g_mp_api->override_addr(self, 0x8001BA20u, metro_distance) != 0) return -1;
    if (g_mp_api->override_addr(self, 0x8001BF6Cu, idol_controller) != 0 ||
        g_mp_api->override_addr(self, 0x8001F4A4u, idol_camera) != 0) return -1;
    if (g_mp_api->override_addr(self, 0x80050648u, idol_action) != 0 ||
        g_mp_api->override_addr(self, 0x800506ACu, idol_action) != 0 ||
        g_mp_api->override_addr(self, 0x8001F24Cu, idol_sequence_camera) != 0) return -1;
    void* view = NULL;
    s_volume_offset = g_mp_api->guest_alloc(self, 3 * sizeof(uint32_t), 4, 0, &view);
    if (!s_volume_offset || !view) return -1;
    memset(view, 0, 3 * sizeof(uint32_t));
    if (g_mp_api->override_addr(self, W_GROUND_PROBE, on_water_probe) != 0) return -1;
    return g_mp_api->override_addr(self, W_AQUARIA_SWIM_ENTRY, on_aquaria_swim_entry);
}

static FILE* s_test_log;
static int test_mode_log(void) { return s_test_log != NULL; }
static void test_log_line(const char* s) { if (s_test_log) { fprintf(s_test_log, "%s\n", s); fflush(s_test_log); } }

static int32_t rd(uint32_t a) { return (int32_t)psx_mod_read_word(a); }

static int in_ram(uint32_t p) { return p >= 0x80000000u && p < 0x80200000u; }

static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

static uint32_t moby_type(uint32_t moby);
static uint32_t hash_object(uint32_t moby, int ai_len);
static uint16_t rd16(uint32_t a);
static void wr16(uint32_t a, uint16_t v);

/* A new level (or a reloaded one): count the mobys and size their blocks. */
#define W_ARRAY_END  0x800670BCu  /* end of the level's fixed moby array */

/* Some scripts control the local Spyro through several level actors. Keep
 * their initial links before any live updates or native script transitions. */
static void mark_local_links(int i, uint32_t ai, uint32_t first, uint32_t last) {
    s_local_actor[i] = 1;
    for (uint32_t off = first; off <= last; off += 4) {
        const uint32_t linked = psx_mod_read_word(ai + off);
        if (linked < (uint32_t)s_count) s_local_actor[linked] = 1;
    }
}

static int hockey_remote, hockey_practice;
static void hockey_reset(void);

static void scan(uint32_t base, uint16_t level) {
    hockey_reset();
    static uint32_t ptrs[W_MAX_MOBYS];
    s_base = base;
    s_level = level;
    memset(&beach, 0, sizeof beach);
    s_local_finish = s_dancers = 0;
    memset(s_remote_break, 0, sizeof s_remote_break);
    memset(&s_puzzle, 0, sizeof s_puzzle);
    s_count = 0;
    s_water_applied = 0;
    s_water_level_tick = 0;
    memset(s_water_surface_ai, 0, sizeof s_water_surface_ai);
    memset(s_local_actor, 0, sizeof s_local_actor);
    memset(&s_glimmer, 0, sizeof s_glimmer);
    s_plate_n = 0;
    s_plate_permanent = 0;
    s_plate_tick = 0;
    s_plate_anims = 0;
    s_plate_sent = 0;
    memset(s_plate_from, 0, sizeof s_plate_from);
    memset(s_shot_seen, 0, sizeof s_shot_seen);
    memset(s_hit, 0, sizeof s_hit);
    /* Only the fixed array: the mobys spawned after it (gems out of a
     * basket, ...) are not at the same index on every instance, and a count
     * that took some of them in differed between players, so every level
     * summary ('L') was refused. */
    const uint32_t end = psx_mod_read_word(W_ARRAY_END);
    if (in_ram(end) && end > base && (end - base) % W_MOBY == 0 && (end - base) / W_MOBY <= W_MAX_MOBYS)
        s_count = (int)((end - base) / W_MOBY);
    else
        while (s_count < W_MAX_MOBYS) {
            const uint32_t m = base + (uint32_t)s_count * W_MOBY;
            if (!rd(m) && !rd(m + 0x0C) && !rd(m + 0x10) && !rd(m + 0x14)) break;
            ++s_count;
        }
    int np = 0;
    for (int i = 0; i < s_count; ++i) {
        const uint32_t p = psx_mod_read_word(base + (uint32_t)i * W_MOBY);
        if (in_ram(p)) ptrs[np++] = p;
    }
    qsort(ptrs, (size_t)np, sizeof(ptrs[0]), cmp_u32);
    memset(s_gem_colour, W_NO_COLOUR, sizeof s_gem_colour);
    memset(s_drop_pending, 0, sizeof s_drop_pending);
    memset(s_drop_sent, 0, sizeof s_drop_sent);
    for (int i = 0; i < s_count; ++i) {
        const uint32_t m = base + (uint32_t)i * W_MOBY;
        const uint32_t p = psx_mod_read_word(m);
        uint32_t len = 0;
        if (in_ram(p) && !(p & 3)) {
            /* Up to the next block of the fixed array. The last one has no
             * known end: what follows can be the data of a moby spawned
             * later, which differs between instances (copying over it made
             * that moby read a bad pointer and crash), so it gets none. */
            for (int k = 0; k < np; ++k)
                if (ptrs[k] > p) { len = ptrs[k] - p; break; }
            if (len > W_AI_MAX) len = W_AI_MAX;
            /* Crush owns six local shield actors at +0x48 and local effect
             * links beyond them. Native cleanup must only see our spawns. */
            if (level == W_CRUSH && i == 0 && moby_type(m) == 143 && len > 0x48) len = 0x48;
            /* The rock a thrower holds (+0x14) was spawned by each client. */
            if (level == W_SHADY && moby_type(m) == 0x14C && len > 0x14) len = 0x14;
            /* the last block (or one followed by the moby array) */
            if (p < base && p + len > base) len = base - p;
        }
        /* The first fish's allocation also contains the entire school's
         * jump reservation and route. Neither belongs to that fish. */
        /* Fish 277 is the final fixed allocation. Its jump velocity and
         * waypoint must travel with phase 4 even without a following AI. */
        if (level == 12 && moby_type(m) == W_IDOL_FISH &&
            in_ram(p) && !(p & 3) && in_ram(p + W_FISH_AI - 1) &&
            (len >= W_FISH_AI || (!len && i == s_count - 1 &&
             psx_mod_read_word(p + 0x28) == W_MOUTH &&
             psx_mod_read_word(p + 0x10) == s_puzzle.jump_slot && s_puzzle.jump_slot)))
            len = W_FISH_AI;
        /* Tower markers have no allocation. Their pointers alias the next
         * ring, manta or guide. A marker update must not reset a local ride.
         * Cloud Temples 28 and 65 alias trolls 29 and 66, and their link to the ice. */
        if ((level == W_AQUARIA || level == W_CLOUD_TEMPLES) && i + 1 < s_count && p == psx_mod_read_word(m + W_MOBY))
            len = 0;
        /* Vases whose pointer is the AI block of seed dispenser 245. */
        if (level == W_ROBOTICA && (i == 243 || i == 244)) len = 0;
        if (level == W_METROPOLIS) len = metro_ai_len(moby_type(m), len);
        s_ai_len[i] = (uint16_t)(len & ~3u);
        s_ai_ptr[i] = p;
        const uint32_t type = moby_type(m);
        if (level == W_HURRICOS && type == 53 && in_ram(p) && in_ram(p + 0x33))
            mark_local_links(i, p, 0x1C, 0x2C);
        if (level == W_HURRICOS && type == W_DIODE_TYPE && in_ram(p) && in_ram(p + 0x5B)) {
            mark_local_links(i, p, 0x48, 0x4C);
            mark_local_links(i, p, 0x54, 0x58);
        }
        if (level == 12 && type == W_IDOL_FISH && len == W_FISH_AI &&
            psx_mod_read_word(p + 0x10) == p + W_FISH_AI &&
            psx_mod_read_word(p + 4) == p + W_FISH_AI + 4)
            s_puzzle.jump_slot = p + W_FISH_AI;
        /* The six dancers drive the shared counters. The controller and
         * its reward NPC must run the final camera and talk queue locally.
         * Streaming either can skip the hand-off or consume the forced talk. */
        if (level == 12 && type == 0x122 && len >= 0x24)
            mark_local_links(i, p, 0x20, 0x20);
        if (level == W_COLOSSUS && i == W_PROFESSOR && type == W_PROFESSOR_TYPE && len >= 0x44)
            mark_local_links(i, p, 0x38, 0x38);
        if (level == W_COLOSSUS && type == W_YETI_TYPE && len >= 0x30)
            mark_local_links(i, p, 0x24, 0x2C);
        if (level == W_COLOSSUS && type == W_COLOSSUS_MONK && len >= 0x68 &&
            psx_mod_read_byte(p) == 5)
            mark_local_links(i, p, 0x5C, 0x64);
        if (level == W_AQUARIA && type == W_HUNTER_MANTA && len >= 0x18)
            mark_local_links(i, p, 0x14, 0x14);
        /* Keep X bit zero for the original temporary plate. Only plates
         * with a linked turtle can acquire a permanent latch. */
        if (level == W_SUNNY && type == W_PLATE_TYPE && len >= 0x1C && s_plate_n < W_MAX_PLATES) {
            const uint32_t anim = psx_mod_read_word(p);
            if (anim <= 3) {
                uint8_t bit = anim == 3 ? 1 : (uint8_t)(2u << anim);
                s_plate_bit[s_plate_n] = bit;
                s_plate_idx[s_plate_n++] = (uint16_t)i;
                s_plate_anims |= 1u << anim;
                if (psx_mod_read_word(p + 0x10)) s_plate_permanent |= bit;
            }
        }
        /* gems: only changes from here on (no first send, no resends) */
        s_sent_hash[i] = moby_type(base + (uint32_t)i * W_MOBY) == 1 ? hash_object(base + (uint32_t)i * W_MOBY, 0) : 0;
        s_sent_age[i] = 0;
        s_gem_done[i] = 0;
        if (i < W_GEM_KEYS) s_gem_counted[i] = 0;
        s_desp_done[i] = 0;
        s_sent_n[i] = s_applied_n[i] = s_kept_n[i] = 0;
        /* This is the native level loader's map for revaluing saved bits.
         * Take it from our level before applying any live moby updates. */
        if (i < W_GEM_KEYS && psx_mod_read_byte(m + 0x3B) == 0x7D) {
            const uint8_t value = psx_mod_read_byte(m + 0x50);
            for (uint8_t colour = 0; colour < 5; ++colour) {
                if (value == psx_mod_read_byte(W_GEM_VALUES + colour)) {
                    s_gem_colour[i] = colour;
                    break;
                }
            }
        }
    }
    /* The mobys spawned while the level was set up, between the fixed array
     * and the array's end marker (+0x48 = 0xFF): parts of fixed objects,
     * like the swim ring of Sunny Beach's ring enemy. They are spawned the
     * same way on every instance, so they sit at the same index; each is
     * still checked against the type it had here. Without them a ring
     * stayed floating for everyone but the player who killed its owner. */
    s_setup = s_count;
    while (s_setup < W_MAX_MOBYS) {
        const uint32_t m = base + (uint32_t)s_setup * W_MOBY;
        if (psx_mod_read_byte(m + 0x48) == 0xFF) break;
        s_setup_type[s_setup] = (uint16_t)moby_type(m);
        /* The hockey goalie and opponent each spawn a setup copy. */
        const uint8_t parent = psx_mod_read_byte(m + 0x3A);
        if (level == W_COLOSSUS && parent < s_count &&
            (s_setup_type[s_setup] == W_HOCKEY_GOALIE || s_setup_type[s_setup] == W_HOCKEY_OPPONENT))
            s_local_actor[s_setup] = s_local_actor[parent];
        s_ai_len[s_setup] = 0;   /* their AI blocks have no known size: moby bytes only */
        s_ai_ptr[s_setup] = psx_mod_read_word(m);
        s_sent_hash[s_setup] = 0;
        s_sent_age[s_setup] = 0;
        s_gem_done[s_setup] = 0;
        s_desp_done[s_setup] = 0;
        s_applied_at[s_setup] = 0;
        s_sent_n[s_setup] = s_applied_n[s_setup] = s_kept_n[s_setup] = 0;
        ++s_setup;
    }
    for (int i = 0; i < s_count; ++i) { s_setup_type[i] = (uint16_t)moby_type(base + (uint32_t)i * W_MOBY); s_applied_at[i] = 0; }
    if (test_mode_log()) {
        char line[512];
        int n = snprintf(line, sizeof line, "scan level %u: %d fixed, %d spawned at setup:", level, s_count, s_setup - s_count);
        for (int i = s_count; i < s_setup && n < (int)sizeof line - 24; ++i) {   /* index:type<parent index:parent type */
            const uint8_t par = psx_mod_read_byte(base + (uint32_t)i * W_MOBY + 0x3A);
            n += snprintf(line + n, sizeof line - (size_t)n, " %d:%u<%u:%u", i, s_setup_type[i], par,
                          par < s_count ? (unsigned)moby_type(base + (uint32_t)par * W_MOBY) : 0u);
        }
        test_log_line(line);
    }
}

/* Index i is synced: in the fixed array, or spawned at setup and still the
 * same kind of object (not a gem, not Sparx). */
static int tracked(int i) {
    if (i < s_count) return 1;
    if (i >= s_setup) return 0;
    const uint32_t t = moby_type(s_base + (uint32_t)i * W_MOBY);
    return t == s_setup_type[i] && t != 1 && t != 0x78;
}

static uint32_t moby_type(uint32_t moby) { return psx_mod_read_word(moby + 0x34) >> 16; }   /* u16 at +0x36 */

static unsigned glacier_builder_bit(int i) {
    return i == 0 ? 1u : i == 11 ? 2u : i == 12 ? 4u : 0u;
}

/* These scripts drive local camera or player state. Their shared effects
 * travel through the level event or purchase summaries. */
static int local_script_actor(int i, uint32_t type) {
    /* A portal opens for each player on its own, from the shared talismans
     * and payments. Its scenery is a separate record (+0x40, how far it is
     * drawn) which only this update fills, so a copied open portal shows an
     * empty frame. */
    if (type == W_LEVEL_PORTAL || type == W_RETURN_PORTAL) return 1;
    if (s_level == W_SKELOS && skelos_local(i, type)) return 1;
    if (s_level == W_BREEZE && breeze_local(i, type)) return 1;
    if (s_level == W_ZEPHYR && zephyr_local(i, type)) return 1;
    if (s_level == W_SCORCH && scorch_local(i, type)) return 1;
    if (s_level == W_FRACTURE && fracture_local(i, type)) return 1;
    if (s_level == W_MAGMA && magma_local(i, type)) return 1;
    if (s_level == W_GULP && gulp_local(i, type)) return 1;
    if (s_level == W_RIPTO && ripto_local(i, type)) return 1;
    if (s_level == W_SHADY && shady_local(i, type)) return 1;
    if (s_level == W_CLOUD_TEMPLES && cloud_local(i, type)) return 1;
    if (s_level == W_MARSH && marsh_local(i, type)) return 1;
    if (s_level == W_ROBOTICA && robo_local(i, type)) return 1;
    if (s_level == W_METROPOLIS && metro_local(i, type)) return 1;
    if (balls_local(type) || s_level == W_DRAGON_SHORES) return 1; /* spyro_mp_shores.h */
    if (type == 0xCE && (s_level == W_SKELOS || s_level == W_ZEPHYR || s_level == W_SHADY ||
                         s_level == W_ROBOTICA)) return 1; /* spyro_mp_jar.h */
    /* Initial ice shells are setup mobys, but a refreeze reuses arbitrary
     * slots. Never apply a peer's shell update or despawn by slot. */
    if (s_level == W_GLACIER && i >= s_count && (type == 0x4B || type == 0xA2)) return 1;
    if (s_level == W_GLACIER && ((type == 0x61 && glacier_builder_bit(i)) ||
                                 (type == 0x99 && i == 33))) return 1;
    /* Tik and Tok own local talk queues, camera paths and HUD state. */
    if (s_level == W_GLACIER && type == 0xC6 && (i == 64 || i == 65)) return 1;
    /* A button's +49 drives the camera and Spyro lock. The fan and its
     * blades also use local sound handles, platform contacts and links. */
    if (s_level == W_HURRICOS && (type == 123 || type == 77 || type == 70)) return 1;
    /* Fence beams are allocated locally, sometimes during the setup scan. */
    if (s_level == W_HURRICOS && (type == 91 || type == 67)) return 1;
    if (s_level == W_HURRICOS && (i == 42 || i == 223 || i == 257 || type == 47 || type == 52 || type == 53))
        return 1;
    if (s_level == W_SUNNY && (type == 0xBA || i == 41 || i == 15 ||
        i == 31 || i == 39 || type == 0xB3)) return 1;
    /* A foreman's dialogue, visibility and camera belong to the local
     * script. The room shares the prerequisites, never the NPC image. */
    if (s_level == 12 && ((type == 0x124 && i >= 267 && i <= 269) ||
        (type == 0x404 && i == W_MOUTH) || (type == 0x1E5 && (s_puzzle.stages & 1)))) return 1;
    if (s_local_actor[i]) return 1;
    /* A plate reads only the local Spyro. Remote presses arrive as 'X'. */
    if (s_level == W_SUNNY && type == W_PLATE_TYPE)
        for (int k = 0; k < s_plate_n; ++k)
            if (s_plate_idx[k] == i) return 1;
    if (s_level == W_GLIMMER) {
        /* The checkpoint zap continues directly into a second dialogue
         * at 0x80074718. Only this Spyro can advance that tutorial. */
        if (type == W_GLIMMER_ZOE && i == W_GLIMMER_TUTORIAL_ZOE) return 1;
        switch (type) {
        /* The big gem's lamp mask launches the camera sequence. Keep its
         * inputs, scripted actors and spawned effects on the same client. */
        case W_GLIMMER_CUTTER:
        case W_GLIMMER_LAMP:
        case W_GLIMMER_LAMP_LIGHT:
        case W_GLIMMER_GEM_ORBIT:
        case W_GLIMMER_GEM_PARTICLE:
        case W_GLIMMER_LAMP_TIMER:
        case W_GLIMMER_BIG_GEM:
        /* The mole's AI holds the pointer to its locally spawned rock (+0x34)
         * and the relocation timer (+0x56): both are local to each client. */
        case W_GLIMMER_LIZARD:
        case W_GLIMMER_ROCK:
        case W_GLIMMER_LIZARD_MARKER:
        case W_GLIMMER_MOLE:
            return 1;
        default:
            return 0;
        }
    }
    if (s_level == W_COLOSSUS) return type == W_YETI_TYPE || type == W_HOCKEY_PUCK ||
        type == W_STATUE_TYPE || type == W_PROFESSOR_TYPE || i == W_STATUE_GHOST;
    /* Each barrier owns locally spawned beams. Native cleanup follows
     * those pointers when the shared child disappears. */
    return s_level == W_AQUARIA && (type == W_AQUARIA_BARRIER || type == W_AQUARIA_KING ||
        type == W_WATER_SWITCH || type == W_SUBMARINE ||
        type == W_SUBMARINE_MONEYBAGS || type == W_HUNTER_MANTA || type == W_MANTA_HUNTER ||
        type == W_MANTA_TARGET);
}

/* Gems (type 1) spin and sparkle all the time: words 0x20..0x30 and
 * 0x44/0x4C change every frame. Their hash leaves those (and the AI block)
 * out, so a gem is sent only when it is picked up. */
static int gem_volatile(uint32_t off) { return (off >= 0x20 && off <= 0x30) || off == 0x44 || off == 0x4C; }

/* Who owns the object at (x,y,z): us when no player in our level is closer
 * (ties go to the lower slot). */
typedef struct { int32_t x, y, z; int slot; } Player;

static int64_t dist2(const Player* p, int32_t x, int32_t y, int32_t z) {
    const int64_t dx = p->x - x, dy = p->y - y, dz = p->z - z;
    return dx * dx + dy * dy + dz * dz;
}

static int we_own_moby(uint32_t m, const Player* me, const Player* others, int n_others);

static int we_own(const Player* me, const Player* others, int n, int32_t x, int32_t y, int32_t z) {
    const int64_t mine = dist2(me, x, y, z);
    for (int i = 0; i < n; ++i) {
        const int64_t d = dist2(&others[i], x, y, z);
        if (d < mine || (d == mine && others[i].slot < me->slot)) return 0;
    }
    return 1;
}

/* Only the nearest player aims the fireball. Native spawn predicts that
 * player's motion and allocates its own trail from the boss's AI arena. */
typedef struct {
    uint8_t tag, level, yaw, spin;
    uint32_t xyz[3], velocity;
} CrushShot;
static int crush_replica, crush_replay;

static void crush_spawn(CPUState* cpu) {
    if (cpu->a0 != 0x90 || cpu->a1 != s_base || s_level != W_CRUSH ||
        !s_base || crush_replay || spyro_mp_net_my_slot() < 0) {
        g_mp_api->base(cpu);
        return;
    }
    if (crush_replica) { cpu->v0 = 0; return; }
    g_mp_api->base(cpu);
    uint32_t m = cpu->v0;
    if (!in_ram(m) || !in_ram(psx_mod_read_word(m))) return;
    uint32_t ai = psx_mod_read_word(m);
    CrushShot shot = {'F', W_CRUSH, psx_mod_read_byte(m + 0x46), psx_mod_read_byte(ai + 9),
                      {0}, psx_mod_read_word(ai)};
    for (int k = 0; k < 3; ++k) shot.xyz[k] = psx_mod_read_word(m + 12 + k * 4);
    spyro_mp_net_send_msg(&shot, sizeof shot);
}

static void crush_receive(const uint8_t* msg) {
    uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(slot) || !in_ram(limit) || slot < psx_mod_read_word(W_ARRAY_END) ||
        slot >= limit - W_MOBY) return;
    if (!s_cpu || !s_base || moby_type(s_base) != 143 ||
        psx_mod_read_word(W_SPAWN_FN_PTR) != W_CRUSH_SPAWN) return;
    CrushShot shot;
    memcpy(&shot, msg, sizeof shot);
    const CPUState saved = *s_cpu;
    s_cpu->a0 = 0x90;
    s_cpu->a1 = s_base;
    crush_replay = 1;
    g_mp_api->call(s_cpu, W_CRUSH_SPAWN);
    crush_replay = 0;
    const uint32_t m = s_cpu->v0;
    *s_cpu = saved;
    if (!in_ram(m) || !in_ram(psx_mod_read_word(m))) return;
    const uint32_t ai = psx_mod_read_word(m);
    for (int k = 0; k < 3; ++k) psx_mod_write_word(m + 12 + k * 4, shot.xyz[k]);
    psx_mod_write_word(ai, shot.velocity);
    psx_mod_write_byte(ai + 9, shot.spin);
    psx_mod_write_byte(m + 0x46, shot.yaw);
}

static uint32_t hash_object(uint32_t moby, int ai_len) {
    uint32_t h = 2166136261u;
    const int gem = moby_type(moby) == 1;
    for (uint32_t off = 0x08; off < W_MOBY; off += 4)   /* not the bucket link (+0x04, +0x34) */
        if (off != 0x34 && (!gem || !gem_volatile(off))) h = (h ^ psx_mod_read_word(moby + off)) * 16777619u;
    const uint32_t p = psx_mod_read_word(moby);
    h = (h ^ p) * 16777619u;
    if (in_ram(p) && !gem)
        for (int off = 0; off < ai_len; off += 4) h = (h ^ psx_mod_read_word(p + (uint32_t)off)) * 16777619u;
    return h | 1u;   /* 0 means "never sent" */
}

static void put16(uint8_t* b, int* n, uint16_t v) { memcpy(b + *n, &v, 2); *n += 2; }
static void put32(uint8_t* b, int* n, uint32_t v) { memcpy(b + *n, &v, 4); *n += 4; }

#define W_GEM_PICKED 0xFDu   /* byte +0x48 of a gem: 1 while it is there */
#define W_DESPAWNED  0xFDu   /* byte +0x48 after Despawn (0x8004132C) */
#define W_BUCKETS    0x80067174u
#define W_COLLECTED  0x80067190u  /* collected bits of the level, one per moby index */
#define W_COLLECT_SUM 0x80066FB0u /* += byte +0x53 & 0x7F per collected moby */
#define W_POWERUP_KILLS 0x80066EFCu  /* local spirits collected, used by gate scripts */
#define W_CLOUD_GATE_OVERRIDE 30u   /* native demo setup at 0x80074660 */
static int despawned(uint32_t m) { return psx_mod_read_byte(m + 0x48) == W_DESPAWNED; }

/* Moves a copy to the bucket of the position it was given. The game only does
 * it when its own update moves the actor, so one that arrived by network and
 * stands still stays in the old bucket, where our Spyro's fire never looks. */
static void relink_bucket(uint32_t m) {
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    const int cell = (rd(m + 0x0C) >> 13) + ((rd(m + 0x10) >> 13) << 5);
    if (bucket < 0 || bucket == cell || cell < 0 || cell >= 1024 || !s_cpu) return;
    /* The native unlink never ends if the moby is missing from its list. */
    uint32_t at = psx_mod_read_word(psx_mod_read_word(W_BUCKETS) + 4u * (uint32_t)bucket);
    for (int k = 0; at != m; ++k, at = psx_mod_read_word(at + 4)) if (k > 600 || !in_ram(at)) return;
    const CPUState saved = *s_cpu;
    s_cpu->a0 = m;
    s_cpu->a1 = 2;
    g_mp_api->call(s_cpu, 0x80041538u);
    *s_cpu = saved;
}

/* Takes moby m out of bucket list b (head [W_BUCKETS] + 4b, next at +4). */
static void unlink_bucket(uint32_t m, int16_t b) {
    uint32_t slot = psx_mod_read_word(W_BUCKETS) + 4u * (uint32_t)b;
    for (int n = 0; n < 4096 && in_ram(slot); ++n) {
        const uint32_t v = psx_mod_read_word(slot);
        if (v == m) { psx_mod_write_word(slot, psx_mod_read_word(m + 4)); return; }
        if (!in_ram(v)) return;
        slot = v + 4;
    }
}

static void mark_collected(int i);

/* +0x48 of a moby that is no longer there: 0xFD (fixed array), 0xFE (a
 * spawned one, after Despawn), 0xFF (the end marker). */
static int gone_byte(uint32_t m) { return psx_mod_read_byte(m + 0x48) >= 0xFDu; }
/* Despawned the way index i is: 0xFD in the fixed array, 0xFE after it. */
static int despawned_i(int i) {
    return psx_mod_read_byte(s_base + (uint32_t)i * W_MOBY + 0x48) == (i < s_count ? 0xFDu : 0xFEu);
}

#define W_DESPAWN_FN 0x8004132Cu

/* What Despawn (0x8004132C) does to a moby of the fixed array. A moby
 * spawned at setup goes through the game's own Despawn, which also keeps
 * the spawned array's free list and AI block allocator; the bucket unlink is
 * ours (Despawn's walk never ends on a moby missing from its list) and
 * +0x34 = -1 tells Despawn to skip its own. */
static void despawn_spawned(uint32_t m) {
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    psx_mod_write_word(m + 0x34, (psx_mod_read_word(m + 0x34) & 0xFFFF0000u) | 0xFFFFu);
    CPUState* c = s_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = m;
    g_mp_api->call(c, W_DESPAWN_FN);
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
}

/* A snapshot can skip the update that removes the six shield segments.
 * Release only children that still belong to this local group. */
static void crush_clear_shield(uint32_t ai) {
    uint32_t first = psx_mod_read_word(W_ARRAY_END), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(first) || !in_ram(limit) || !s_cpu) return;
    for (unsigned i = 0; i < 6; ++i) {
        uint32_t link = ai + 0x48 + i * 4, child = psx_mod_read_word(link);
        psx_mod_write_word(link, 0);
        if (child < first || child >= limit || (child - first) % W_MOBY ||
            gone_byte(child) || moby_type(child) != 0x219) continue;
        uint32_t data = psx_mod_read_word(child);
        if (in_ram(data) && psx_mod_read_word(data + 4) == i) despawn_spawned(child);
    }
}

/* Winter Tundra's rock (type 682) spawns its orb while the breaker's native
 * update runs, so a replicated despawn has to spawn it as well. The rock is
 * marked collected only once the orb is taken, as the game does: until then it
 * comes back on a reload, which gives whoever lost the orb another try. */
#define W_TUNDRA        50
#define W_TUNDRA_INDEX  21u
#define W_TUNDRA_ROCK   682u
#define W_ORB_TYPE      113u
#define W_ROCK_ORB      2u     /* orb number, orb AI +0x12 */

static int tundra_rock(int i) {
    return s_level == W_TUNDRA && i < s_count && moby_type(s_base + (uint32_t)i * W_MOBY) == W_TUNDRA_ROCK;
}

/* What 0x80078AE4-0x80078B28 does. 0: no room, try again on the next summary. */
static int rock_orb_taken(void) {
    return (psx_mod_read_byte(W_LEVEL_ORBS + W_TUNDRA_INDEX) >> W_ROCK_ORB) & 1;
}
static int spawn_rock_orb(uint32_t rock) {
    if (rock_orb_taken()) return 1;
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    const uint32_t spawn = psx_mod_read_word(W_SPAWN_FN_PTR);
    if (!s_cpu || !in_ram(slot) || !in_ram(limit) || !in_ram(spawn) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return 0;
    CPUState* c = s_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = W_ORB_TYPE;
    c->a1 = rock;
    g_mp_api->call(c, spawn);
    const uint32_t orb = c->v0;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    if (!in_ram(orb) || !in_ram(psx_mod_read_word(orb))) return 0;
    psx_mod_write_byte(psx_mod_read_word(orb) + 0x12, W_ROCK_ORB);
    psx_mod_write_byte(psx_mod_read_word(orb) + 0x13, 0);
    psx_mod_write_byte(orb + 0x54, W_ROCK_ORB);
    psx_mod_write_word(orb + 0x14, psx_mod_read_word(orb + 0x14) + 300u);
    return 1;
}

/* A partner took the orb: ours goes too, unless we are already taking it. */
static void remove_rock_orb(void) {
    if (s_level != W_TUNDRA || !s_base || !s_cpu || psx_mod_read_word(W_LEVEL_ADDR) != W_TUNDRA) return;
    for (int i = 0; i < s_count; ++i)
        if (tundra_rock(i)) mark_collected(i);
    for (int i = s_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        const int parent = psx_mod_read_byte(m + 0x3A);
        if (moby_type(m) == W_ORB_TYPE && !psx_mod_read_byte(m + 0x48) && tundra_rock(parent)) despawn_spawned(m);
    }
}

static void despawn_local(int i) {
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
    if (local_script_actor(i, moby_type(m)) || metro_counts(i)) return;
    if (i >= s_count) {
        if (!tracked(i) || gone_byte(m) || !s_cpu) return;
        despawn_spawned(m);
        s_desp_done[i] = 1;
        ++s_desp_applied;
        return;
    }
    if (despawned(m) || m >= psx_mod_read_word(W_ARRAY_END)) return;
    const int rock = tundra_rock(i);
    if (rock && !spawn_rock_orb(m)) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    if (!rock || rock_orb_taken()) mark_collected(i);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
    s_desp_done[i] = 1;
    ++s_desp_applied;
}

static void announce_despawns(void) {
    uint8_t msg[8 + 2 * 64];
    int n = 0;
    for (int i = 0; i < s_setup && n < 64; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        const uint32_t type = moby_type(m);
        if (s_desp_done[i] || type == 1 || skelos_lizard(i) || breeze_mine(i) >= 0 || local_script_actor(i, type) || !despawned_i(i)) continue;
        if (i >= s_count && (moby_type(m) != s_setup_type[i] || s_setup_type[i] == 0x78)) continue;
        const uint16_t idx = (uint16_t)i;
        memcpy(msg + 8 + 2 * n++, &idx, 2);
    }
    if (!n) return;
    msg[0] = 'D'; msg[1] = (uint8_t)n;
    memcpy(msg + 2, &s_level, 2);
    memcpy(msg + 4, &s_base, 4);
    if (spyro_mp_net_send_msg(msg, 8 + 2 * n)) {
        for (int k = 0; k < n; ++k) { uint16_t idx; memcpy(&idx, msg + 8 + 2 * k, 2); s_desp_done[idx] = 1; }
        s_desp_sent += (unsigned)n;
    }
}
static int gem_picked(uint32_t m) { return (psx_mod_read_word(m + 0x48) & 0xFF) == W_GEM_PICKED; }

static void announce_gems(void) {
    for (int i = 0; i < s_count; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (s_gem_done[i] || moby_type(m) != 1 || !gem_picked(m)) continue;
        uint8_t msg[10] = {'G', 0};
        memcpy(msg + 2, &s_level, 2);
        memcpy(msg + 4, &s_base, 4);
        const uint16_t idx = (uint16_t)i;
        memcpy(msg + 8, &idx, 2);
        if (spyro_mp_net_send_msg(msg, sizeof(msg))) { s_gem_done[i] = 1; ++s_gems_sent; }
    }
}

/* Puts gem i on our Spyro: the game picks it up the normal way. */
#define W_GEMS_PICKED  0x800670B0u  /* count; colour ring at W_GEM_RING + (count & 31) */
#define W_GEM_RING     0x80078218u
#define W_LEVEL_TARGET 0x800647F4u  /* byte per level: all its gems = 100 * this */
#define W_ORB_TARGET   0x800648D4u  /* byte per level: its orb flags when all are found */
#define W_ALL_GEMS_MSG 0x800676B8u  /* 0x78 = "all gems" message */

/* MarkCollected (0x8004C3D4) */
static void mark_collected(int i) {
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
    const uint32_t word = W_COLLECTED + 4u * (uint32_t)(i >> 5);
    const uint32_t bit = 1u << (i & 31);
    if (psx_mod_read_word(word) & bit) return;
    psx_mod_write_word(word, psx_mod_read_word(word) | bit);
    psx_mod_write_word(W_COLLECT_SUM, psx_mod_read_word(W_COLLECT_SUM) + (psx_mod_read_byte(m + 0x53) & 0x7Fu));
}

/* AddGem uses the same durable bit for a loose gem and a container's child.
 * The summary counts historic pickups silently, without queueing sounds. */
static int count_gem(uint8_t colour, int key, int live) {
    const uint32_t n = psx_mod_read_word(W_LEVEL_INDEX);
    if (n >= W_LEVELS || colour >= 5) return 0;
    if (key >= 0 && key < s_count && key < W_GEM_KEYS) {
        const uint32_t a = W_GEM_BITS + W_GEM_BYTES * n + 4u * (uint32_t)(key >> 5);
        const uint32_t bit = 1u << (key & 31);
        const uint32_t have = psx_mod_read_word(a);
        if (have & bit) return 0;
        psx_mod_write_word(a, have | bit);
        mark_collected(key);
        s_gem_counted[key] = 1;
    }
    const uint32_t value = psx_mod_read_byte(W_GEM_VALUES + colour);
    const uint32_t lg = W_LEVEL_GEMS + 4u * n;
    psx_mod_write_word(lg, psx_mod_read_word(lg) + value);
    psx_mod_write_word(W_TOTAL_GEMS, psx_mod_read_word(W_TOTAL_GEMS) + value);
    if (live) {
        const uint32_t picked = psx_mod_read_word(W_GEMS_PICKED);
        psx_mod_write_byte(W_GEM_RING + (picked & 31u), colour);
        psx_mod_write_word(W_GEMS_PICKED, picked + 1);
        if (psx_mod_read_word(lg) == 100u * psx_mod_read_byte(W_LEVEL_TARGET + n) &&
            (psx_mod_read_byte(W_LEVEL_ORBS + n) != psx_mod_read_byte(W_ORB_TARGET + n) ||
             psx_mod_read_byte(W_TALISMANS + n) == 0))
            psx_mod_write_word(W_ALL_GEMS_MSG, 0x78);
    }
    return 1;
}

/* We may have broken the container locally and left its child unpicked. */
static void remove_gem_source(int key) {
    despawn_local(key);
    if (s_setup_type[key] == 1 || !s_cpu) return;
    for (int i = s_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (!gone_byte(m) && moby_type(m) == 1 && psx_mod_read_byte(m + 0x3A) == key)
            despawn_spawned(m);
    }
}

/* 'J': level, moby array address and a bitmap of containers with a live
 * child. The parent's durable gem bit is authoritative once collected.
 * The dynamic slot and all guest pointers belong to the receiving game. */
#define W_DROP_GEM      0x80039334u

static int gem_container(unsigned key) {
    return key < (unsigned)s_count && key < UINT8_MAX &&
        s_gem_colour[key] != W_NO_COLOUR && s_setup_type[key] != 1;
}

static int spawn_container_gem(unsigned key) {
    const uint32_t parent = s_base + key * W_MOBY;
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT);
    const uint32_t limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(slot + W_MOBY - 1) || !in_ram(slot) || !in_ram(limit) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY ||
        !in_ram(psx_mod_read_word(W_SPAWN_FN_PTR)) ||
        psx_mod_read_byte(parent + 0x50) != psx_mod_read_byte(W_GEM_VALUES + s_gem_colour[key]))
        return 0;
    CPUState* c = s_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = parent;
    c->a1 = 1;   /* Toss at the container, without the local Spyro's attack influencing it. */
    c->a2 = c->a3 = 0;
    g_mp_api->call(c, W_DROP_GEM);
    const int spawned = c->v0 == slot && moby_type(slot) == 1;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    if (spawned) {
        despawn_local((int)key);
        ++s_drop_spawned;
    }
    return spawned;
}

static void sync_container_gems(void) {
    uint8_t msg[W_DROP_LEN] = {'J'};
    uint8_t* live = msg + 8;
    const unsigned level_index = psx_mod_read_word(W_LEVEL_INDEX);
    if (level_index >= W_LEVELS) return;
    const uint32_t collected = W_GEM_BITS + W_GEM_BYTES * level_index;
    for (int i = s_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (gone_byte(m) || moby_type(m) != 1) continue;
        const unsigned key = psx_mod_read_byte(m + 0x3A);
        if (gem_container(key)) live[key / 8] |= 1u << (key % 8);
    }
    int any_live = 0;
    for (unsigned byte = 0; byte < W_GEM_BYTES; ++byte) {
        const unsigned taken = psx_mod_read_byte(collected + byte);
        live[byte] &= ~taken;
        s_drop_pending[byte] &= ~taken;
        if (s_drop_pending[byte]) {
            for (unsigned bit = 0; bit < 8; ++bit) {
                const unsigned mask = 1u << bit;
                if (!(s_drop_pending[byte] & mask)) continue;
                const unsigned key = byte * 8 + bit;
                if (!gem_container(key)) s_drop_pending[byte] &= ~mask;
                else if (live[byte] & mask) {
                    despawn_local((int)key);
                    s_drop_pending[byte] &= ~mask;
                } else if (spawn_container_gem(key)) {
                    s_drop_pending[byte] &= ~mask;
                    live[byte] |= mask;
                }
            }
        }
        any_live |= live[byte];
    }
    if (!any_live) {
        memset(s_drop_sent, 0, sizeof s_drop_sent);
        return;
    }
    if (memcmp(live, s_drop_sent, W_GEM_BYTES) == 0 && s_frame % W_SUMMARY != 0) return;
    memcpy(msg + 2, &s_level, 2);
    memcpy(msg + 4, &s_base, 4);
    if (spyro_mp_net_send_msg(msg, sizeof msg)) memcpy(s_drop_sent, live, W_GEM_BYTES);
}

static int pick_gem(int i) {
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
    s_gem_done[i] = 1;
    /* A gem from a container counts as the container (+0x3A: its index). */
    const uint8_t owner = psx_mod_read_byte(m + 0x3A);
    const int counted = count_gem(psx_mod_read_byte(m + 0x49), owner != 0xFF ? owner : i, 1);
    despawn_local(i);
    return counted;
}

/* Spawned gems: a gem that comes out of a basket, a vase, ... is a moby
 * spawned past the fixed array (the level's spawn function sets its +0x3A
 * to the container's index), at an index that differs between players, and
 * Despawn leaves 0xFE in its +0x48, not 0xFD. So 'G' never announced them:
 * those gems were the ones that did not count for the other player. They
 * are taken from AddGem itself (spyro_mp_world_add_gem, called by the
 * override of 0x80039678) and announced as
 *   u8 'H', u8 colour, u16 level, u32 moby array address, u8 container
 *   index (0xFF = none), u8 0, u16 serial
 * Messages are unreliable, so each is sent W_DYN_SENDS times, a few frames
 * apart; live-only gems are keyed by (sender, serial), and container gems
 * are also keyed by their durable collected bit. */
#define W_DYN_PENDING 32
#define W_DYN_SENDS   4
#define W_DYN_SEEN    64
typedef struct { uint8_t msg[12]; uint8_t sends; unsigned due; } DynGem;   /* msg[0] = 0: free */
static DynGem s_dyn[W_DYN_PENDING];
static uint16_t s_dyn_serial;
static uint16_t s_dyn_seen[SPYRO_MP_MAX_PLAYERS][W_DYN_SEEN];
static uint8_t s_dyn_seen_n[SPYRO_MP_MAX_PLAYERS], s_dyn_seen_at[SPYRO_MP_MAX_PLAYERS];
static unsigned s_dyn_sent, s_dyn_recv;

/* Queues a 12-byte message for the repeated sends (see above); bytes 10-11
 * get its serial. */
static void queue_rel(const uint8_t* msg10) {
    DynGem* d = 0;
    for (int i = 0; i < W_DYN_PENDING && !d; ++i)
        if (!s_dyn[i].msg[0]) d = &s_dyn[i];
    if (!d) d = &s_dyn[s_dyn_serial % W_DYN_PENDING];
    const uint16_t serial = ++s_dyn_serial;
    memcpy(d->msg, msg10, 10);
    memcpy(d->msg + 10, &serial, 2);
    d->sends = 0;
    d->due = s_frame;
}

/* 1: this gem already counted. One that Sparx is bringing us when a partner
 * picks theirs still reaches AddGem, some 20 frames after we removed it. */
int spyro_mp_world_add_gem(uint32_t gem) {
    if (!s_base || gem < s_base || !in_ram(gem) || spyro_mp_net_my_slot() < 0) return 0;
    const uint32_t index = (gem - s_base) / W_MOBY;
    const uint32_t key = index < (uint32_t)s_count ? index : psx_mod_read_byte(gem + 0x3A);
    if (key < (uint32_t)s_count && key < W_GEM_KEYS && s_gem_counted[key]) return 1;
    if (index < (uint32_t)s_count) return 0;
    uint8_t m[10] = { 'H', psx_mod_read_byte(gem + 0x49) };
    memcpy(m + 2, &s_level, 2);
    memcpy(m + 4, &s_base, 4);
    m[8] = psx_mod_read_byte(gem + 0x3A);
    queue_rel(m);
    return 0;
}

/* Terrain animations. Gates, bridges and fences that open are terrain
 * animations: 0x8002365C(id, and, or) changes the flags of every entry of
 * animation id (byte 1; the lists at 0x800681D4, 7 x {count, pointer to
 * count entry pointers}, entry byte 0 = id), and (id, 0xFC, 0) starts one.
 * Only the game of the player who triggered it calls it: Hurricos' fences
 * vanished for everyone (their moby is synced) but stayed solid for the
 * others. So each call from gameplay that changes the flags is sent as
 *   u8 'A', u8 id, u16 level, u32 moby array address, u8 and, u8 or, u16 serial
 * (repeated like 'H') and the receivers make the same call. Calls during
 * the first W_ANIM_QUIET ticks of a level are the level's own set-up, done
 * by every player, and are not sent. */
#define W_ANIM_LISTS  0x800681D4u
#define W_LEVEL_TICK  0x80067008u
#define W_ANIM_FN     0x8002365Cu
#define W_ANIM_FRAME  0x80023710u
#define W_ANIM_QUIET  30
static int s_anim_remote;          /* our own call for a received 'A' */
static unsigned s_anim_sent, s_anim_recv;

static int water_anim(uint32_t id) {
    return s_level == W_AQUARIA && ((id >= 1u && id <= 5u) || (id >= 8u && id <= 13u));
}

int spyro_mp_world_gate_started(uint32_t id) {
    return s_base && s_level == 12 && id < 5 && (s_puzzle.gates & (1u << id)) &&
           psx_mod_read_word(W_LEVEL_ADDR) == 12;
}

static int local_terrain_anim(uint32_t id) {
    if (s_level == W_GLACIER && id == 5) return 1; /* Catapult */
    if (s_level == W_DRAGON_SHORES && !id) return 1; /* The dunk tank */
    if (s_level == W_SKELOS && !id) return 1; /* Bridge, shared by NPC 52 */
    /* The flames of fires 2, 10, 14 and 19, and the water of controller 25. */
    if (s_level == W_BREEZE && ((id >= 1 && id <= 4) || id == 7)) return 1;
    /* Eight plants and the munitions scene, started by each client's own actor. */
    if (s_level == W_ZEPHYR && id <= 8) return 1;
    if (s_level == W_SCORCH && id == 1) return 1; /* Lever 51 */
    if (s_level == W_MAGMA && id == 1) return 1; /* The volcano's lid */
    if (s_level == W_FRACTURE && id <= 6) return 1; /* The temple's layers, opened by the freed satyrs */
    /* Each native diode runs phase 3 once, including collision playback. */
    if (s_level == W_HURRICOS && (id < 6 || (id >= 11 && id <= 13) || (id >= 17 && id <= 22))) return 1;
    if (s_level == 12 && (id < 5 || id == 8)) return 1;
    /* Each plate restarts its door every frame while held and reverses it
     * after release. Forwarded starts toggled the other client's door. */
    if (s_level == W_SUNNY && id < 32 && (s_plate_anims & (1u << id))) return 1;
    /* The initial drop plays on both clients. A completed room also calls
     * TerrainAnimFlags before setting frame 38, so ignore that effect. */
    return water_anim(id) || (s_level == W_COLOSSUS && id == W_YETI_TERRAIN &&
        psx_mod_read_byte(W_YETI_DEFEATED) == 1);
}

uint32_t spyro_mp_world_anim_flags(uint32_t id) {
    uint32_t h = 0;
    for (uint32_t l = 0; l < 7; ++l) {
        const uint32_t count = psx_mod_read_word(W_ANIM_LISTS + 8u * l), list = psx_mod_read_word(W_ANIM_LISTS + 8u * l + 4u);
        if (!in_ram(list) || count > 512) continue;
        for (uint32_t k = 0; k < count; ++k) {
            const uint32_t e = psx_mod_read_word(list + 4u * k);
            if (in_ram(e) && psx_mod_read_byte(e) == (id & 0xFFu)) h = h * 31u + psx_mod_read_byte(e + 1) + 1u;
        }
    }
    return h;
}

static void fracture_note_anim(uint32_t id);

void spyro_mp_world_anim_changed(uint32_t id, uint32_t and_mask, uint32_t or_bits) {
    if (s_level == W_FRACTURE && !s_anim_remote && and_mask == 0xFC) fracture_note_anim(id);
    if (s_anim_remote || !s_base || spyro_mp_net_my_slot() < 0 || psx_mod_read_word(W_STATE_ADDR) != 0 ||
        psx_mod_read_word(W_LEVEL_TICK) < W_ANIM_QUIET)
        return;
    if (speedway_level(s_level) || local_terrain_anim(id)) return;
    uint8_t m[10] = { 'A', (uint8_t)id };
    memcpy(m + 2, &s_level, 2);
    memcpy(m + 4, &s_base, 4);
    m[8] = (uint8_t)and_mask;
    m[9] = (uint8_t)or_bits;
    queue_rel(m);
    ++s_anim_sent;
}

static void restore_water_volumes(CPUState* cpu, uint32_t ai) {
    const uint32_t groups = psx_mod_read_word(W_VOLUME_GROUPS);
    const uint32_t count = psx_mod_read_word(W_VOLUME_COUNT);
    if (!count || count > W_VOLUME_MAX || !in_ram(groups) || !in_ram(groups + 0x1Cu * count - 1u)) return;
    for (unsigned j = 0; j < 4; ++j) {
        const uint8_t volume = psx_mod_read_byte(ai + 0x05 + j);
        if (volume == UINT8_MAX) continue;
        const int32_t z = (int16_t)rd16(ai + 0x0C + 2 * j);
        psx_mod_write_word(s_volume_offset + 8, (uint32_t)z);
        cpu->a0 = volume;
        cpu->a1 = s_volume_offset;
        g_mp_api->call(cpu, W_MOVE_VOLUME);
    }
    for (unsigned j = 0; j < 4; ++j) {
        const uint8_t group = psx_mod_read_byte(ai + 0x18 + j);
        if (group == UINT8_MAX) continue;
        for (unsigned k = 0; k < count; ++k) {
            const uint32_t entry = groups + 0x1Cu * k;
            if (rd16(entry + 2) != group) continue;
            cpu->a0 = rd16(entry);
            cpu->a1 = 1;
            g_mp_api->call(cpu, W_ENABLE_VOLUME);
        }
    }
}

/* Aquaria uses two-frame collision animations. A repeated start toggles
 * back to the old geometry. Choose the frame from the switches instead. */
static int water_collision_frame(unsigned id, uint8_t completed) {
    const int third = completed & W_AQUARIA_FINAL_FLOOD;
    if (id == 1) return third ? 0 : (completed & 1u) ? 1 : -1;
    if (id == 2) return third ? 0 : (completed & 2u) ? 1 : -1;
    if (id >= 3 && id <= 5 && (completed & 2u)) return 1;
    if ((id == 8 || id == 12) && third) return 1;
    return -1;
}

static void sync_water_collision(uint8_t completed) {
    const uint32_t table = W_ANIM_LISTS + 6u * 8u;
    const uint32_t count = psx_mod_read_word(table), list = psx_mod_read_word(table + 4);
    if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4u * count - 1u)) return;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = psx_mod_read_word(list + 4u * i);
        if (!in_ram(entry) || !in_ram(entry + 3)) continue;
        const int frame = water_collision_frame(psx_mod_read_byte(entry), completed);
        if (frame < 0) continue;
        const uint8_t flags = psx_mod_read_byte(entry + 1);
        if ((flags & 2u) && psx_mod_read_byte(entry + 2) != frame)
            psx_mod_write_byte(entry + 1, (uint8_t)(flags & 0xFCu));
    }
}

/* A player already below the flooded surface can miss the stock downward
 * swim probe. Search above its origin and keep the result only for water. */
static void on_water_probe(CPUState* cpu) {
    const uint32_t point = cpu->a0;
    const int retry = cpu->ra == W_SWIM_PROBE_RETURN && s_base && s_level == W_AQUARIA &&
                      s_water_applied && psx_mod_read_word(W_STATE_ADDR) == 0;
    g_mp_api->base(cpu);
    if (!retry || (cpu->v0 && psx_mod_read_word(W_PROBE_HIT_WATER))) return;

    const CPUState original = *cpu;
    uint32_t results[(W_PROBE_HIT_WATER - W_PROBE_RESULTS) / 4u + 1u];
    for (unsigned i = 0; i < sizeof results / sizeof results[0]; ++i)
        results[i] = psx_mod_read_word(W_PROBE_RESULTS + 4u * i);

    const uint32_t z = psx_mod_read_word(point + 8);
    const uint32_t extra_height = (s_water_applied & 6u)
        ? W_SWIM_PROBE_DEEP_EXTRA_HEIGHT : W_SWIM_PROBE_EXTRA_HEIGHT;
    psx_mod_write_word(point + 8, z + extra_height);
    cpu->a0 = point;
    cpu->a1 = extra_height;
    g_mp_api->base(cpu);
    const uint32_t surface = cpu->v0;
    const int found_water = surface > z && psx_mod_read_word(W_PROBE_HIT_WATER);
    psx_mod_write_word(point + 8, z);
    *cpu = original;
    if (found_water) {
        cpu->v0 = surface;
        return;
    }
    for (unsigned i = 0; i < sizeof results / sizeof results[0]; ++i)
        psx_mod_write_word(W_PROBE_RESULTS + 4u * i, results[i]);

    /* The original mesh leaves gaps at walkable edges of the flooded bay.
     * Supply its water plane to this player probe so buoyancy works there. */
    const int32_t plane = aquaria_water_plane();
    if (plane) {
        cpu->v0 = (uint32_t)plane;
        psx_mod_write_word(W_PROBE_HIT_WATER, 4);
    }
}

#include "spyro_mp_glacier.h"
#include "spyro_mp_skelos.h"
#include "spyro_mp_breeze.h"
#include "spyro_mp_cannon.h"

/* At the controller's distance check, all six dancer states are available.
 * Count each once, even when a remote snapshot replays a regeneration. */
static void idol_controller(CPUState* cpu) {
    /* Tok tests the leopard's distance, not the local player's. Only the
     * escort should start the native camera and the following dialogue. */
    if (cpu->ra == 0x8007E62Cu && glacier_active() && ice.remote_escort &&
        cpu->a0 == s_base + 65 * W_MOBY + 12 && cpu->a1 == s_base + 34 * W_MOBY + 12) {
        cpu->v0 = 7000;
        return;
    }
    if (cpu->ra == 0x8007E2B8u && s_base && s_level == 12 &&
        psx_mod_read_word(W_LEVEL_ADDR) == 12 && in_ram(cpu->s1)) {
        unsigned mask = 0, broken = 0, settled = 0, found = 0;
        int local = 0;
        for (int i = 0; i < s_setup && found < 6; ++i) {
            const uint32_t m = s_base + W_MOBY * (uint32_t)i;
            if (moby_type(m) != 0x121) continue;
            const uint32_t ai = psx_mod_read_word(m);
            if (!in_ram(ai) || psx_mod_read_word(ai + 4) != (cpu->s3 - s_base) / W_MOBY) continue;
            const unsigned bit = 1u << found++;
            const unsigned phase = psx_mod_read_byte(m + 0x48);
            const unsigned idol = psx_mod_read_word(ai);
            if (phase != 1 && phase != 2 && phase != 5) {
                if (!phase && idol < (unsigned)s_setup &&
                    !psx_mod_read_byte(s_base + W_MOBY * idol + 0x48))
                    s_remote_break[i] = s_remote_break[idol] = 0;
                continue;
            }
            ++broken;
            settled += phase == 5;
            mask |= bit;
            if (!(s_dancers & bit) && idol < (unsigned)s_setup) {
                const uint32_t target = s_base + W_MOBY * idol;
                const Player me = { rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8), 0 };
                local |= (rd(W_SPYRO_ADDR + 0x58) == 9 || rd(W_SPYRO_ADDR + 0x50) == 0x3D) &&
                    dist2(&me, rd(target + 12), rd(target + 16), rd(target + 20)) < 0x1000 * 0x1000 &&
                    !s_remote_break[idol] && !s_remote_break[i];
            }
        }
        const unsigned state = psx_mod_read_byte(cpu->s3 + 0x48);
        if (found == 6 && (state < 4 || state == 9)) {
            if (mask != s_dancers) s_local_finish = broken == 6 && local;
            const uint32_t before = psx_mod_read_word(cpu->s1 + 4);
            const uint32_t counts = broken | (settled << 16);
            if (before != counts) psx_mod_write_word(cpu->s1 + 4, counts);
            if (getenv("SPYRO_MP_IDOL_LOG") && (mask != s_dancers || before != counts))
                g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol mask=%02x counters=%08x -> %08x local=%d",
                              mask, before, counts, s_local_finish);
            s_dancers = mask;
        }
    }
    g_mp_api->base(cpu);
}

static void idol_camera(CPUState* cpu) {
    if (cpu->ra == 0x8007E390u && s_base && s_level == 12 && !s_local_finish) {
        if (getenv("SPYRO_MP_IDOL_LOG")) g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol spectator camera skipped");
        return;
    }
    if (magma_camera(cpu)) return;
    g_mp_api->base(cpu);
}

static int idol_recent(unsigned tick, unsigned limit) {
    return tick && s_frame - tick <= limit;
}

/* These calls are inside the native action branches. A received moby
 * snapshot can advance the puzzle without executing the local action. */
static void idol_action(CPUState* cpu) {
    if (s_level == W_SUNNY && beach.remote &&
        (cpu->ra == 0x8007AACCu || cpu->ra == 0x8007AC10u)) {
        for (int j = 0; j < 13; ++j)
            if (beach.mirrors[j] == cpu->s3) beach.hit[j] = cpu->ra == 0x8007AACCu ? 4 : 2;
    }
    if (s_base && s_level == 12 && psx_mod_read_word(W_LEVEL_ADDR) == 12) {
        const uint32_t m = cpu->s3;
        const unsigned idx = (m - s_base) / W_MOBY;
        if (idx < (unsigned)s_setup && m == s_base + idx * W_MOBY) {
            switch (cpu->ra) {
            case 0x800827DCu: { /* Local step toggled three yellow platforms. */
                int all = 1;
                for (int i = 0; i < s_setup; ++i) {
                    uint32_t tile = s_base + (unsigned)i * W_MOBY;
                    if (moby_type(tile) != 0x1E5) continue;
                    uint32_t ai = psx_mod_read_word(tile);
                    if (!in_ram(ai) || !psx_mod_read_byte(ai)) { all = 0; break; }
                }
                s_puzzle.yellow = all ? s_frame : 0;
                break;
            }
            case 0x8008128Cu: /* Native flame contact before the flight. */
                s_puzzle.launched[idx] = s_frame;
                if (getenv("SPYRO_MP_IDOL_LOG"))
                    g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol launch slot=%d school=%d fish=%u",
                                  spyro_mp_net_my_slot(), s_puzzle.school, idx);
                break;
            case 0x800819F0u: { /* Same fish reached the mouth. */
                const uint32_t ai = cpu->s4;
                if (!in_ram(ai)) break;
                const int mine = idol_recent(s_puzzle.launched[idx], 180);
                const unsigned colour = rd16(cpu->s1);
                /* The same flight can reach the mouth on both simulations.
                 * Only the level leader commits the score and penalty. */
                if (colour < 6 && (s_puzzle.leader != (unsigned)spyro_mp_net_my_slot() ||
                    idol_recent(s_puzzle.swallowed[idx], 45))) {
                    uint32_t tally = ai + 2 * colour;
                    if (rd16(tally)) wr16(tally, rd16(tally) - 1);
                }
                if (!mine) {
                    s_puzzle.swallowed[idx] = s_frame;
                    break;
                }
                s_puzzle.hit_tick = s_frame;
                s_puzzle.hit_index = idx;
                s_puzzle.last_owner = (unsigned)spyro_mp_net_my_slot();
                s_puzzle.swallowed[idx] = s_frame;
                unsigned score = 0;
                for (unsigned i = 0; i < 4; ++i)
                    score += rd16(ai + 2 * i);
                const unsigned goal = rd16(ai + 0x10);
                s_puzzle.fish = goal && score >= goal && !psx_mod_read_word(ai + 8) &&
                    idol_recent(s_puzzle.launched[idx], 180) ? s_frame : 0;
                s_puzzle.launched[idx] = 0;
                break;
            }
            }
        }
    }
    g_mp_api->base(cpu);
}

static void idol_sequence_camera(CPUState* cpu) {
    if (s_base && s_level == W_HURRICOS && cpu->ra == 0x80073784u &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_HURRICOS && !h_reward_player()) return;
    if (s_base && s_level == 12 && (cpu->ra == 0x8007F908u || cpu->ra == 0x8007FACCu) &&
        !idol_recent(s_puzzle.sequence, 900)) return;
    g_mp_api->base(cpu);
}

/* Sample before applying packets. The overlay checks this same contact
 * pointer at 0x80082B1C and enters phase 1 on a tile press. */
static void idol_contacts(void) {
    if (s_puzzle.fish_dialog && psx_mod_read_byte(s_puzzle.fish_dialog + 0x48) != 2)
        s_puzzle.fish_dialog = 0;
    const uint32_t m = psx_mod_read_word(W_SPYRO_ADDR + 0x144);
    if (m < s_base || (m - s_base) % W_MOBY || (m - s_base) / W_MOBY >= (unsigned)s_setup ||
        moby_type(m) < 0x223 || moby_type(m) > 0x228 || psx_mod_read_byte(m + 0x48) != 1) return;
    s_puzzle.tile = m;
    s_puzzle.tile_tick = s_frame;
    const uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai)) return;
    const unsigned idx = psx_mod_read_word(ai + 4);
    if (idx >= (unsigned)s_setup) return;
    const uint32_t board = psx_mod_read_word(s_base + idx * W_MOBY);
    if (!in_ram(board)) return;
    for (unsigned off = 0; off < 12; off += 4)
        if (psx_mod_read_word(board + off) != 0x00010001u) return;
    s_puzzle.sequence = s_frame;
}

static int idol_relocation(CPUState* cpu) {
    int local;
    uint32_t npc = cpu->s3;
    switch (cpu->ra) {
    case 0x8007EC00u: /* Supercharge reward, queued at 0x8007EB70. */
        local = s_local_finish;
        npc = cpu->s0;
        break;
    case 0x8007F7DCu: /* The NPC resumes after accepting the fishing challenge. */
        local = s_puzzle.fish_dialog == npc;
        s_puzzle.fish_dialog = 0;
        return local;
    case 0x8007F3E0u:
        if (!in_ram(cpu->s2)) return 0;
        if (psx_mod_read_byte(cpu->s2) == 3) {
            local = idol_recent(s_puzzle.yellow, 120);
            s_puzzle.yellow = 0;
        } else {
            local = idol_recent(s_puzzle.fish, 180) || s_puzzle.final_throw;
            s_puzzle.fish = 0;
            s_puzzle.final_throw = 0;
        }
        break;
    case 0x80082E70u:
        local = s_puzzle.tile == cpu->s3 && idol_recent(s_puzzle.tile_tick, 90);
        s_puzzle.tile = 0;
        npc = cpu->s0;
        break;
    case 0x8007FA94u:
        local = idol_recent(s_puzzle.sequence, 900);
        s_puzzle.sequence = 0;
        npc = cpu->s0;
        break;
    default: return 1;
    }
    if (local) {
        s_puzzle.reward_npc = npc;
        s_puzzle.reward_tick = s_frame;
    } else if (in_ram(npc) && in_ram(psx_mod_read_word(npc))) {
        /* The overlay queued forced conversation immediately before the move. */
        psx_mod_write_byte(psx_mod_read_word(npc) + 5, 0);
    }
    return local;
}

static void on_aquaria_swim_entry(CPUState* cpu) {
    if (cpu->ra == 0x8007E364u && glacier_active() && !glacier_reward_player()) {
        /* Tik queued the conversation before calling the native zap. */
        uint32_t ai = psx_mod_read_word(s_base + 64 * W_MOBY);
        if (in_ram(ai)) psx_mod_write_byte(ai + 5, 0);
        return;
    }
    if (s_base && s_level == W_HURRICOS && cpu->ra == 0x8007A2F8u &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_HURRICOS && !h_reward_player()) return;
    if (s_base && s_level == 12 && psx_mod_read_word(W_LEVEL_ADDR) == 12) {
        const int allow = idol_relocation(cpu);
        if (getenv("SPYRO_MP_IDOL_LOG"))
            g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol relocation ra=%08x allow=%d", cpu->ra, allow);
        if (!allow) return;
    }
    if (cpu->ra == W_AQUARIA_SWIM_ENTRY_RETURN && psx_mod_read_word(W_LEVEL_ADDR) == W_AQUARIA &&
        spyro_mp_net_my_slot() >= 0) {
        /* Finish the activator's native cutscene at their current position.
         * The shared water physics handles the movement state afterwards. */
        cpu->a0 = W_SPYRO_ADDR;
        cpu->a1 = (uint32_t)psx_mod_read_byte(W_SPYRO_ADDR + 0x0E) << 4;
        cpu->a3 = 0;
    }
    g_mp_api->base(cpu);
}

static void run_anim(const uint8_t* msg) {
    if (!s_cpu) return;
    CPUState* c = s_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = msg[1];
    c->a1 = msg[8];
    c->a2 = msg[9];
    s_anim_remote = 1;
    g_mp_api->call(c, W_ANIM_FN);
    s_anim_remote = 0;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    ++s_anim_recv;
}

#include "spyro_mp_zephyr.h"
#include "spyro_mp_scorch.h"
#include "spyro_mp_fracture.h"
static int shores_talk_blocked(uint32_t npc);   /* spyro_mp_shores.h */
static void shores_talk_started(uint32_t npc);
#include "spyro_mp_magma.h"
#include "spyro_mp_gulp.h"
#include "spyro_mp_shady.h"
#include "spyro_mp_cloud.h"
#include "spyro_mp_marsh.h"
#include "spyro_mp_robotica.h"
#include "spyro_mp_metropolis.h"
#include "spyro_mp_balls.h"
static void shots_spawn(CPUState* cpu);
#include "spyro_mp_ripto.h"
#include "spyro_mp_shots.h"
#include "spyro_mp_plant.h"
#include "spyro_mp_shark.h"
#include "spyro_mp_jar.h"

static void restore_water_animation(CPUState* cpu, unsigned id, unsigned frame) {
    cpu->a0 = id;
    cpu->a1 = frame;
    cpu->a2 = 0;
    g_mp_api->call(cpu, W_ANIM_FRAME);
    cpu->a0 = id;
    cpu->a1 = 0xFC;
    cpu->a2 = 0;
    g_mp_api->call(cpu, W_ANIM_FN);
}

/* A remote rescue can arrive after this tower left the update radius.
 * Mirror the cleanup at 0x8007D810 using only our own effects and sound. */
static void aquaria_barrier(CPUState* cpu, uint32_t m, uint32_t ai) {
    if (gone_byte(m) || !in_ram(ai) || !in_ram(ai + 0x33)) return;
    const unsigned child = psx_mod_read_word(ai + 0x30);
    if (child >= (unsigned)s_count || !despawned_i(child)) return;
    const CPUState saved = *cpu;
    const uint32_t sound = psx_mod_read_word(ai + 0x24);
    if (sound != UINT32_MAX) {
        cpu->a0 = m;
        cpu->a1 = sound;
        g_mp_api->call(cpu, 0x80050B74u);
        if (cpu->v0) {
            cpu->a0 = sound;
            g_mp_api->call(cpu, 0x80050A40u);
        }
        psx_mod_write_word(ai + 0x24, UINT32_MAX);
    }
    for (unsigned off = 4; off <= 0x18; off += 4) {
        const uint32_t beam = psx_mod_read_word(ai + off);
        if (beam >= s_base + s_count * W_MOBY && in_ram(beam + W_MOBY - 1) &&
            (beam - s_base) % W_MOBY == 0 && !gone_byte(beam) &&
            moby_type(beam) == (off == 0x18 ? 0x1D7 : 0x1C1))
            despawn_spawned(beam);
        psx_mod_write_word(ai + off, 0);
    }
    despawn_spawned(m);
    *cpu = saved;
}

/* Rebuild the native switch pose, terrain playback and collision volumes
 * from the same completed mask, including after a local level reload. */
static uint8_t sync_water_progress(CPUState* cpu) {
    if (s_level != W_AQUARIA) return 0;
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (tick < s_water_level_tick) s_water_applied = 0;
    s_water_level_tick = tick;
    if (tick < W_ANIM_QUIET) return 0;

    uint32_t mobys[3] = {0}, scripts[3] = {0};
    uint8_t ready = 0, remote_fills = 0;
    int busy = 0;
    for (int i = 0; i < s_count; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (moby_type(m) == W_AQUARIA_BARRIER) {
            aquaria_barrier(cpu, m, s_ai_ptr[i]);
            continue;
        }
        if (moby_type(m) != W_WATER_SWITCH) continue;
        const uint32_t ai = s_ai_ptr[i];
        if (!in_ram(ai) || !in_ram(ai + 0x27)) continue;
        const unsigned anim = rd16(ai + 0x24);
        if (anim < W_AQUARIA_FIRST_FILL || anim > W_AQUARIA_THIRD_FILL) continue;
        const unsigned index = anim - W_AQUARIA_FIRST_FILL;
        const uint8_t bit = (uint8_t)(1u << index);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (state == 2) s_water_finished |= bit;
        if (state == 1) busy = 1;
        if (!(s_water_finished & bit)) continue;
        if (state == 0) {
            s_water_applied &= (uint8_t)~bit;
            remote_fills |= bit;
        }
        if (state > 2) continue;
        ready |= bit;
        mobys[index] = m;
        scripts[index] = ai;
        if (index < 2) s_water_surface_ai[index] = ai;
    }
    if (busy) return 0;
    const uint8_t dirty = ready & (uint8_t)~s_water_applied;
    if (dirty) {
        const CPUState original = *cpu;
        for (unsigned i = 0; i < 3; ++i) {
            if (!scripts[i]) continue;
            restore_water_volumes(cpu, scripts[i]);
            if (!(dirty & (1u << i))) continue;
            const uint32_t m = mobys[i];
            /* The native exit starts each surface animation at frame 27.
             * The first switch also moves a gate to its final frame 15. */
            if (i == 0 && psx_mod_read_byte(scripts[i] + 1) == 13)
                restore_water_animation(cpu, 13, 14);
            restore_water_animation(cpu, W_AQUARIA_FIRST_FILL + i, 27);
            psx_mod_write_byte(m + 0x3C, 1);
            psx_mod_write_byte(m + 0x3D, 1);
            psx_mod_write_byte(m + 0x3E, 0);
            psx_mod_write_byte(m + 0x3F, 0);
            psx_mod_write_byte(m + 0x40, 0);
            psx_mod_write_byte(m + 0x42, 1);  /* native pressed pose */
            psx_mod_write_byte(m + 0x48, 2);
            psx_mod_write_byte(m + 0x49, 3);
            psx_mod_write_byte(m + 0x4A, 0);
        }
        /* Talking before the last fill consumes the automatic greeting.
         * Offer the new conversation once, even to the button activator. */
        if ((dirty & W_AQUARIA_FINAL_FLOOD) && s_count > 225 &&
            !psx_mod_read_byte(W_TALISMANS + 5)) {
            const uint32_t npc = s_base + 225 * W_MOBY;
            const uint32_t ai = psx_mod_read_word(npc);
            if (moby_type(npc) == W_AQUARIA_SEAHORSE && in_ram(ai) && in_ram(ai + 5) &&
                psx_mod_read_byte(ai + 5) == 0xFF)
                psx_mod_write_byte(ai + 5, 1);
        }
        *cpu = original;
        s_water_applied |= dirty;
    }
    if (ready) sync_water_collision(ready);
    return remote_fills;
}

typedef struct {
    int32_t min_x, max_x, min_y, max_y;
} WaterFootprint;

/* Follow the switch's collision footprints out from its swim entrance.
 * The small margin covers seams and the edge of the yellow bridge. Some
 * switches also change geometry in distant rooms. */
static int in_water_room(uint32_t ai, int32_t x, int32_t y, const Player* me) {
    const uint32_t groups = psx_mod_read_word(W_VOLUME_GROUPS);
    const uint32_t count = psx_mod_read_word(W_VOLUME_COUNT);
    const uint32_t meshes = psx_mod_read_word(W_COLLISION_MESHES);
    if (!count || count > W_VOLUME_MAX || !in_ram(groups) ||
        !in_ram(groups + 0x1Cu * count - 1u) || !in_ram(meshes)) return 0;

    uint8_t linked[256] = {0};
    for (unsigned j = 0; j < 4; ++j) {
        linked[psx_mod_read_byte(ai + 0x18 + j)] = 1;
        if ((int16_t)rd16(ai + 0x0C + 2 * j) > 0)
            linked[psx_mod_read_byte(ai + 0x05 + j)] = 1;
    }
    linked[UINT8_MAX] = 0;

    WaterFootprint room[W_VOLUME_MAX + 1] = { { x, x, y, y } };
    unsigned size = 1;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t entry = groups + 0x1Cu * i;
        const unsigned group = rd16(entry + 2), id = rd16(entry);
        if (group >= sizeof linked || !linked[group] || id >= W_VOLUME_MAX ||
            !in_ram(meshes + 4u * id + 3u)) continue;
        const uint32_t mesh = psx_mod_read_word(meshes + 4u * id);
        if (!in_ram(mesh) || !in_ram(mesh + 0x0Bu)) continue;
        room[size++] = (WaterFootprint){
            (int16_t)rd16(mesh + 0x0A) * 16 - W_WATER_ROOM_MARGIN,
            (int16_t)rd16(mesh + 0x02) * 16 + W_WATER_ROOM_MARGIN,
            (int16_t)rd16(mesh + 0x08) * 16 - W_WATER_ROOM_MARGIN,
            (int16_t)rd16(mesh) * 16 + W_WATER_ROOM_MARGIN,
        };
    }
    /* The prefix of the array is the connected component discovered so far. */
    unsigned connected = 1;
    for (unsigned i = 0; i < connected; ++i) {
        if (me->x >= room[i].min_x && me->x <= room[i].max_x &&
            me->y >= room[i].min_y && me->y <= room[i].max_y) return 1;
        for (unsigned j = connected; j < size; ++j) {
            if (room[i].min_x > room[j].max_x || room[i].max_x < room[j].min_x ||
                room[i].min_y > room[j].max_y || room[i].max_y < room[j].min_y) continue;
            const WaterFootprint adjoining = room[j];
            room[j] = room[connected];
            room[connected++] = adjoining;
        }
    }
    return 0;
}

static int32_t aquaria_water_plane(void) {
    if (s_water_applied & W_AQUARIA_FINAL_FLOOD) return 0;
    const Player me = { rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8), 0 };
    for (unsigned i = 0; i < sizeof s_water_surface_ai / sizeof s_water_surface_ai[0]; ++i) {
        const uint32_t ai = s_water_surface_ai[i];
        if (!ai || !in_ram(ai + 0x33)) continue;
        const uint32_t guide = psx_mod_read_word(ai + 0x30);
        if (!in_ram(guide) || !in_ram(guide + 0x23)) continue;
        const int32_t z = rd(guide + 0x14);
        if (me.z <= z + 0x264 && in_water_room(ai, rd(guide + 0x0C), rd(guide + 0x10), &me)) return z;
    }
    return 0;
}

/* Both pools beside Moneybags retain their native surface at Z 14336
 * after switch 205. The raised dock between them stays dry. */
static int aquaria_submarine_dock(const Player* me) {
    return me->x >= 60000 && me->x <= 82000 && me->y <= 27000;
}

/* A remote fill can leave Spyro well below the surface. Start a dive in
 * place once, then let the usual swimming controls handle surfacing. The
 * final flood has no lower surface and also covers the return window. */
static void sync_underwater(CPUState* cpu, const Player* me, uint8_t remote_fills) {
    if (s_level != W_AQUARIA || !rd16(W_SWIM_PURCHASE) || me->z < 0) return;
    const int flooded = s_water_applied & W_AQUARIA_FINAL_FLOOD;
    if (flooded && me->z >= W_AQUARIA_FLOOD_CEILING) return;
    unsigned action = W_SWIM_UNDERWATER;
    if (flooded && aquaria_submarine_dock(me)) {
        /* A dive carried in from a fully flooded room has no surface
         * plane. Above probe range it otherwise persists in midair. */
        if (me->z <= W_AQUARIA_DOCK_SURFACE + 0x264 ||
            rd(W_SPYRO_ADDR + 0x50) != W_SWIM_UNDERWATER) return;
        action = W_FALL_ACTION;
    } else {
        if (psx_mod_read_word(W_SPYRO_ADDR + 0x58) > 1) return;
        if (!flooded && (!remote_fills || aquaria_water_plane() <= me->z + 0x400)) return;
    }
    const CPUState original = *cpu;
    cpu->a0 = action;
    g_mp_api->call(cpu, W_SET_ACTION);
    *cpu = original;
}

/* The Yeti's idle script checks the defeated flag before its local room
 * trigger. It restores the rock, terrain and actors via the native branch
 * at 0x80081CA4 without requesting a camera or moving the local Spyro. */
/* Only suppress the room trigger while another player is watching. The
 * original drop plays through terrain sync and the defeated branch seats
 * the rock at frame 38. Expire the claim if that player leaves. */
static void yeti_room_check(CPUState* cpu) {
    if (s_base && s_level == W_SUNNY && psx_mod_read_word(W_LEVEL_ADDR) == W_SUNNY &&
        (cpu->ra == 0x8007CFECu || cpu->ra == 0x8007D004u)) {
        /* Walking out loses the round. With someone else at the pot it
         * goes on with them. */
        g_mp_api->base(cpu);
        if (cpu->v0 && sunny_yield(0)) cpu->v0 = 0;
        return;
    }
    if (s_base && s_level == W_SUNNY && psx_mod_read_word(W_LEVEL_ADDR) == W_SUNNY &&
        (cpu->ra == 0x8007CF84u || cpu->ra == 0x8007CF9Cu)) {
        if (beach.remote && s_frame < beach.until) {
            cpu->v0 = 0;
            return;
        }
        uint32_t ai = psx_mod_read_word(s_base + 31 * W_MOBY);
        g_mp_api->base(cpu);
        if (cpu->v0 && in_ram(ai) && in_ram(ai + 0x94)) {
            /* The two rounds share a schedule. Reset before the first
             * native countdown, including after a checkpoint restore. */
            unsigned phase = psx_mod_read_word(ai + 0x94);
            if (phase == 1 || phase == 5) {
                psx_mod_write_byte(ai + 0x42, phase == 5 ? psx_mod_read_byte(ai + 0x40) : 0);
                psx_mod_write_word(ai + 0x48, 0);
            }
        }
        return;
    }
    if (cpu->ra == 0x80081E88u && s_base && s_level == W_COLOSSUS &&
        s_frame < s_yeti_remote_until && cpu->a0 == W_SPYRO_ADDR &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_COLOSSUS) {
        cpu->v0 = 0;
        return;
    }
    g_mp_api->base(cpu);
}

static void sync_yeti_progress(void) {
    if (s_level != W_COLOSSUS) return;
    if (psx_mod_read_byte(W_YETI_DEFEATED) == 1) s_yeti_finished = 1;
    else if (s_yeti_finished) psx_mod_write_byte(W_YETI_DEFEATED, 1);
    uint32_t m = s_base + 16 * W_MOBY;
    unsigned state = s_count > 16 && moby_type(m) == W_YETI_TYPE ? psx_mod_read_byte(m + 0x48) : 0;
    s_yeti_playing = !s_yeti_finished && ((state >= 1 && state <= 5) || state == 0x61 || state == 0x62);
}

static void send_level_events(void) {
    if (s_level == W_HURRICOS && (s_diodes || s_fan_buttons)) {
        uint8_t msg[10] = { 'U', s_diodes };
        memcpy(msg + 2, &s_level, 2);
        memcpy(msg + 4, &s_base, 4);
        msg[8] = s_sockets;
        msg[9] = s_fan_buttons;
        spyro_mp_net_send_msg(msg, sizeof msg);
        return;
    }
    const uint8_t completed = s_level == W_SUNNY ? s_plate_latched
        : s_level == W_AQUARIA ? s_water_finished
        : s_level == W_COLOSSUS ? s_yeti_finished | (s_yeti_playing << 1) : 0;
    if (!completed) return;
    uint8_t msg[W_LEVEL_EVENT_BYTES] = { 'U', completed };
    memcpy(msg + 2, &s_level, 2);
    memcpy(msg + 4, &s_base, 4);
    spyro_mp_net_send_msg(msg, sizeof msg);
}

/* The native check consumes AI +5 before StartDialog. Only remember a
 * successful Triangle request with no queued conversation. The game still
 * decides proximity, facing, eligibility and which dialogue to start. */
static void on_talk_check(CPUState* cpu) {
    const uint32_t npc = cpu->a0;
    if (cpu->ra == 0x8007B3B4u && glacier_active() && npc >= s_base &&
        npc < s_base + 31 * W_MOBY && !((npc - s_base) % W_MOBY)) {
        int group = glacier_group((npc - s_base) / W_MOBY);
        if (group >= 0 && (glacier_speaking(group) || glacier_finished(group))) {
            cpu->v0 = 0;
            return;
        }
    }
    /* The final seahorse leaves its waiting dialogue only while switch
     * 205 is moving (0x80078F44). Remote fills skip straight to state 2.
     * Mirror the idle transition at 0x8007CF98 and let the next update
     * run the normal talisman conversation and local eligibility check. */
    if (s_level == W_AQUARIA && cpu->ra == 0x80078F58u && s_base && s_count > 225 &&
        npc == s_base + 225 * W_MOBY && moby_type(npc) == W_AQUARIA_SEAHORSE &&
        psx_mod_read_byte(npc + 0x48) == 3 && psx_mod_read_byte(s_base + 205 * W_MOBY + 0x48) == 2) {
        psx_mod_write_byte(npc + 0x48, 0);
        const uint8_t anim = psx_mod_read_byte(npc + 0x3D);
        if (anim) {
            psx_mod_write_byte(npc + 0x40, 0x72);
            psx_mod_write_byte(npc + 0x3C, anim);
            psx_mod_write_byte(npc + 0x3E, psx_mod_read_byte(npc + 0x3F));
            psx_mod_write_byte(npc + 0x3D, 0);
            psx_mod_write_byte(npc + 0x3F, 0);
        }
        cpu->v0 = 0;
        return;
    }
    /* Only advance an idle Hunter. A local ride and its reward dialogue
     * must finish on their own before a remote win changes the invitation. */
    if (s_level == W_AQUARIA && s_base && s_count > 215 && npc == s_base + 215 * W_MOBY &&
        moby_type(npc) == W_MANTA_HUNTER && !psx_mod_read_byte(npc + 0x48) &&
        !psx_mod_read_byte(s_base + 213 * W_MOBY + 0x48)) {
        const uint32_t hunter = psx_mod_read_word(npc);
        const unsigned flags = psx_mod_read_byte(W_LEVEL_ORBS + 5);
        const unsigned round = flags & 4 ? 2 : flags & 2 ? 1 : 0;
        if (in_ram(hunter) && in_ram(hunter + 0x49) && psx_mod_read_byte(hunter + 0x49) < round) {
            psx_mod_write_byte(hunter + 0x49, round);
            psx_mod_write_byte(hunter + 2, round == 2 ? 9 : 10);
        }
    }
    if (s_level == W_HURRICOS && s_base && npc == s_base + 42 * W_MOBY &&
        psx_mod_read_byte(npc + 0x49) && !h_reward_player() && !(psx_mod_read_byte(W_LEVEL_ORBS + 4) & 2)) {
        cpu->v0 = 0;
        return;
    }
    if (s_level == W_SUNNY && s_base &&
        ((npc == s_base + 31 * W_MOBY && beach.remote && s_frame < beach.until) ||
         (npc == s_base + 41 * W_MOBY && beach.mask == 127 &&
          beach.winner != (unsigned)spyro_mp_net_my_slot() && !(psx_mod_read_byte(W_LEVEL_ORBS + 6) & 1)))) {
        cpu->v0 = 0;
        return;
    }
    if ((scorch_active() && scorch_talk_blocked(npc)) || (fracture_active() && fracture_talk_blocked(npc)) ||
        shores_talk_blocked(npc)) {
        cpu->v0 = 0;
        return;
    }
    if (s_level == W_COLOSSUS && npc == s_base + W_PROFESSOR * W_MOBY &&
        s_statues.completed_at && s_frame - s_statues.completed_at < 600 &&
        s_statues.finisher != spyro_mp_net_my_slot() && !(psx_mod_read_byte(W_LEVEL_ORBS + 3) & 4)) {
        cpu->v0 = 0;
        return;
    }
    if (hockey_remote && !hockey_practice && s_level == W_COLOSSUS && npc == s_base + 19 * W_MOBY) {
        cpu->v0 = 0;
        return;
    }
    const uint32_t ai = in_ram(npc) && !(npc & 3) ? psx_mod_read_word(npc) : 0;
    const int manual = in_ram(ai) && in_ram(ai + 5) && !psx_mod_read_byte(ai + 5) &&
                       (psx_mod_read_word(0x800683A4u) & 0x10);
    g_mp_api->base(cpu);
    s_manual_talk = manual && cpu->v0 == 1 ? npc : 0;
    if (cpu->v0 == 1) shores_talk_started(npc);
}

/* A streamed NPC can reach StartDialog (0x80015BE4) on every client.
 * A dialog is refused for a moby updated from another
 * player in the last W_TALK_REMOTE frames unless the local game accepted
 * a manual request or a known local reward. Returns 1 to refuse. */
#define W_TALK_NPC    0x80066F78u /* the moby of the open dialog */
#define W_TALK_REMOTE 300   /* 5 s: the talker sends nothing while its dialog is open */
int spyro_mp_world_refuse_dialog(uint32_t moby) {
    const int manual = s_manual_talk == moby;
    s_manual_talk = 0;
    if (!s_base || moby < s_base || (moby - s_base) % W_MOBY) return 0;
    const int i = (int)((moby - s_base) / W_MOBY);
    if (i >= s_setup) return 0;
    /* The answer to a Yes/No menu starts another dialog of the NPC we are
     * already talking to. Moneybags has taken the gems by then, so refusing
     * it would leave his menu open. */
    if (psx_mod_read_word(W_STATE_ADDR) == 1 && psx_mod_read_word(W_TALK_NPC) == moby) return 0;
    /* Builder states 20/21 and the automatic request bit are local.
     * The native thaw or successful proximity check owns this request,
     * even if another player last moved the builder. */
    if (glacier_active() && glacier_group(i) >= 0 && moby_type(moby) == 0x61 &&
        psx_mod_read_byte(moby + 0x48) == 20) return 0;
    if (s_level == 12 && moby_type(moby) == 0x232 && getenv("SPYRO_MP_IDOL_LOG"))
        g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol reward dialogue npc=%d local=%d finisher=%d remote_tick=%u",
                      i, s_local_actor[i], s_local_finish, s_applied_at[i]);
    if (s_level == 12 && s_puzzle.reward_npc == moby && idol_recent(s_puzzle.reward_tick, 60)) {
        s_puzzle.reward_npc = 0;
        return 0;
    }
    if (s_level == 12 && moby_type(moby) == 0x124) {
        const uint32_t ai = psx_mod_read_word(moby);
        if (in_ram(ai) && psx_mod_read_byte(ai) == 4) {
            s_puzzle.fish_dialog = moby;
            return 0;
        }
    }
    if (!manual && s_applied_at[i] && s_frame - s_applied_at[i] <= W_TALK_REMOTE) return 1;
    return 0;
}

static void send_dyn_gems(void) {
    static const unsigned gap[W_DYN_SENDS] = { 0, 10, 30, 90 };
    for (int i = 0; i < W_DYN_PENDING; ++i) {
        DynGem* d = &s_dyn[i];
        if (!d->msg[0] || (int)(s_frame - d->due) < 0) continue;
        if (!spyro_mp_net_send_msg(d->msg, sizeof(d->msg))) continue;
        ++s_dyn_sent;
        if (++d->sends < W_DYN_SENDS) d->due += gap[d->sends] - gap[d->sends - 1];
        else d->msg[0] = 0;
    }
}

static int dyn_seen(int from, uint16_t serial) {
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS) return 1;
    for (int i = 0; i < s_dyn_seen_n[from]; ++i)
        if (s_dyn_seen[from][i] == serial) return 1;
    s_dyn_seen[from][s_dyn_seen_at[from]] = serial;
    s_dyn_seen_at[from] = (uint8_t)((s_dyn_seen_at[from] + 1) % W_DYN_SEEN);
    if (s_dyn_seen_n[from] < W_DYN_SEEN) ++s_dyn_seen_n[from];
    return 0;
}

/* Moneybags. The game keeps what can be bought in a table at 0x80064670:
 * W_PAYMENTS entries of { s16 price, s16 paid } (1 = paid; the swim, climb
 * and headbash abilities are entries 4, 5 and 6). Paying takes the price off
 * the gem total (dialogue opcode at 0x8003A6C4). The flags go out with the
 * progress message; a receiver that had not paid sets the flag and pays the
 * price too. What the payment opens is built at level load from the flag
 * (Glimmer's Moneybags code, 0x8007DED0: under 10 ticks into the level a
 * set flag puts the bridge out and despawns him), so a level we are not in
 * needs nothing more. For the level we are in, kPayLive says what the
 * payer's game does on the spot: Glimmer's bridge is terrain animation 1,
 * started by 0x8002365C(1, 0xFC, 0) (0x8007E0A8). */
#define W_PAY_TABLE   0x80064670u
#define W_PAYMENTS    37
#define W_PAY_FREE    2
#define W_TERRAIN_ANIM 0x8002365Cu  /* (id, and-mask, or-bits) on the flags of terrain animation id */
static const struct { uint16_t level; uint8_t entry, anim; } kPayLive[] = {
    { 11, 3, 1 },   /* Glimmer: the bridge (100 gems) */
};
static int s_pay_live[W_PAYMENTS];   /* entry paid by another player, effect still to run */
static unsigned s_pay_merged;

static uint16_t rd16(uint32_t a) { return (uint16_t)(psx_mod_read_word(a & ~3u) >> (8 * (a & 2))); }
static void wr16(uint32_t a, uint16_t v) {
    const uint32_t w = psx_mod_read_word(a & ~3u), sh = 8 * (a & 2);
    psx_mod_write_word(a & ~3u, (w & ~(0xFFFFu << sh)) | ((uint32_t)v << sh));
}

/* Entries without a price that only remember what was done: Ripto beaten, and
 * the tokens, the gate and the theatre door of Dragon Shores. */
static int pay_progress(int k) { return k == 15 || (k >= 19 && k <= 28) || k == 34 || k == 35; }

static void merge_payments(const uint8_t* theirs) {
    for (int k = 0; k < W_PAYMENTS; ++k) {
        uint16_t paid; memcpy(&paid, theirs + 2 * k, 2);
        const uint32_t e = W_PAY_TABLE + 4u * (uint32_t)k;
        const int16_t price = (int16_t)rd16(e);
        if (pay_progress(k) && paid == 1 && !price && !rd16(e + 2)) { wr16(e + 2, 1); ++s_pay_merged; }
        /* 2 is an ability nobody paid for: the host's cheat grants those. */
        if (!paid || paid == W_PAY_FREE || rd16(e + 2) || price <= 0) continue;
        /* The durable gem summary can arrive after this progress packet.
         * Retry with the next progress packet once its price can be debited. */
        const uint32_t total = psx_mod_read_word(W_TOTAL_GEMS);
        if (total < (uint32_t)price) continue;
        wr16(e + 2, paid);
        psx_mod_write_word(W_TOTAL_GEMS, total - (uint32_t)price);
        s_pay_live[k] = 1;
        ++s_pay_merged;
    }
}

/* The abilities cheat. The game's own button code (0x80054540) also marks
 * swim, climb and headbash with 2: usable, and left out when a load takes
 * what was paid off the gem total (0x80076C68). */
static void unlock_abilities(int on) {
    if (!on || psx_mod_read_word(W_STATE_ADDR) || psx_mod_read_word(W_DEMO_ADDR)) return;
    for (uint32_t k = 4; k <= 6; ++k) {
        const uint32_t paid = W_PAY_TABLE + 4u * k + 2u;
        if (!rd16(paid)) wr16(paid, W_PAY_FREE);
    }
}

static void run_pay_live(CPUState* cpu) {
    for (int k = 0; k < W_PAYMENTS; ++k) {
        if (!s_pay_live[k]) continue;
        s_pay_live[k] = 0;
        for (size_t i = 0; i < sizeof(kPayLive) / sizeof(kPayLive[0]); ++i) {
            if (kPayLive[i].entry != k || kPayLive[i].level != s_level || !cpu) continue;
            const uint32_t a0 = cpu->a0, a1 = cpu->a1, a2 = cpu->a2, v0 = cpu->v0;
            cpu->a0 = kPayLive[i].anim;
            cpu->a1 = 0xFC;
            cpu->a2 = 0;
            g_mp_api->call(cpu, W_TERRAIN_ANIM);
            cpu->a0 = a0; cpu->a1 = a1; cpu->a2 = a2; cpu->v0 = v0;
        }
    }
}

static void send_summary(void) {
    static uint8_t msg[10 + 2 * (W_MAX_MOBYS / 8)];
    const int bytes = (s_count + 7) / 8;
    memset(msg, 0, sizeof(msg));
    msg[0] = 'L';
    memcpy(msg + 2, &s_level, 2);
    memcpy(msg + 4, &s_base, 4);
    const uint16_t count = (uint16_t)s_count;
    memcpy(msg + 8, &count, 2);
    for (int i = 0; i < s_count; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        const uint32_t type = moby_type(m);
        if (type == 1 && (s_gem_done[i] || gem_picked(m))) msg[10 + (i >> 3)] |= (uint8_t)(1u << (i & 7));
        else if (type != 1 && !skelos_lizard(i) && breeze_mine(i) < 0 && !local_script_actor(i, type) && despawned(m))
            msg[10 + bytes + (i >> 3)] |= (uint8_t)(1u << (i & 7));
    }
    if (spyro_mp_net_send_msg(msg, 10 + 2 * bytes)) ++s_sum_sent;
}

static unsigned s_prog_sent, s_prog_recv, s_prog_merged;
static unsigned s_snap_n, s_snap_big;
static uint64_t s_snap_sum;
static int64_t s_snap_max;

static unsigned speedway_victories(void);
static void speedway_merge_victories(unsigned mask);

static void send_progress(void) {
    uint8_t msg[W_PROGRESS_LEN] = {'P', (uint8_t)speedway_victories()};
    for (int n = 0; n < W_LEVELS; ++n) {
        const uint32_t g = psx_mod_read_word(W_LEVEL_GEMS + 4u * (uint32_t)n);
        memcpy(msg + 4 + 4 * n, &g, 4);
        msg[4 + 4 * W_LEVELS + n] = psx_mod_read_byte(W_LEVEL_ORBS + (uint32_t)n);
        msg[4 + 5 * W_LEVELS + n] = psx_mod_read_byte(W_TALISMANS + (uint32_t)n);
    }
    for (int k = 0; k < W_PAYMENTS; ++k) {
        const uint16_t paid = rd16(W_PAY_TABLE + 4u * (uint32_t)k + 2);
        memcpy(msg + 4 + 6 * W_LEVELS + 2 * k, &paid, 2);
    }
    if (spyro_mp_net_send_msg(msg, sizeof(msg))) ++s_prog_sent;
}

static int popcount8(unsigned v) { int c = 0; for (; v; v &= v - 1) ++c; return c; }

/* Guidebook and level gems. The guidebook lists a level by name (and lets
 * it be opened) only when its byte in W_VISITED is set (0x8004F6F4), and
 * its percentage (0x8003CCB4) comes from the level's gems, orbs and
 * talisman. Which gems of a level were taken is kept in W_GEM_BITS (bit
 * per moby index, set by AddGem); the level load (0x8001D340) counts the
 * level's gems again from those bits and moves the total by the
 * difference, so merging only the counts was undone the moment the other
 * player entered the level (one player 161 gems there, the other 251). So
 * both go out every W_BITS_EVERY frames and are OR'ed in:
 *   u8 'B', u8 0, u16 0, W_LEVELS bytes visited, W_LEVELS x 32 bytes gem bits
 * In the active level, apply only missing bits with a local gem mapping.
 * The same bit is checked by the live messages before adding value. */
#define W_VISITED     0x8006B084u   /* byte per level index: 1 = visited */
#define W_BITS_EVERY  120
#define W_BITS_LEN    (4 + W_LEVELS + W_GEM_BYTES * W_LEVELS)
static unsigned s_bits_sent, s_bits_recv, s_bits_merged;

/* Glimmer stores the tutorial's seen flag in the same table as gems.
 * Keep it local even when a peer visits Glimmer before we enter it. */
static uint32_t shared_collectible_bits(int level_index, int word, uint32_t bits) {
    if (level_index == W_GLIMMER_LEVEL_INDEX && word == W_GLIMMER_TUTORIAL_ZOE / 32)
        bits &= ~(1u << (W_GLIMMER_TUTORIAL_ZOE % 32));
    return bits;
}

static void send_bits(void) {
    static uint8_t msg[W_BITS_LEN];
    memset(msg, 0, sizeof(msg));
    msg[0] = 'B';
    for (int n = 0; n < W_LEVELS; ++n) msg[4 + n] = psx_mod_read_byte(W_VISITED + (uint32_t)n);
    for (int k = 0; k < 8 * W_LEVELS; ++k) {
        const uint32_t w = shared_collectible_bits(k / 8, k % 8,
            psx_mod_read_word(W_GEM_BITS + 4u * (uint32_t)k));
        memcpy(msg + 4 + W_LEVELS + 4 * k, &w, 4);
    }
    if (spyro_mp_net_send_msg(msg, sizeof(msg))) ++s_bits_sent;
}

static int collect_saved_gem(int key) {
    if (s_gem_colour[key] == W_NO_COLOUR || !count_gem(s_gem_colour[key], key, 0)) return 0;
    if (s_setup_type[key] == 1) s_gem_done[key] = 1;
    remove_gem_source(key);
    return 1;
}

static void merge_bits(const uint8_t* msg) {
    ++s_bits_recv;
    const uint32_t here = psx_mod_read_word(W_LEVEL_INDEX);
    for (int n = 0; n < W_LEVELS; ++n) {
        if (msg[4 + n] && !psx_mod_read_byte(W_VISITED + (uint32_t)n)) {
            psx_mod_write_byte(W_VISITED + (uint32_t)n, msg[4 + n]);
            ++s_bits_merged;
        }
        for (int j = 0; j < W_GEM_BYTES / 4; ++j) {
            const uint32_t a = W_GEM_BITS + W_GEM_BYTES * (uint32_t)n + 4u * (uint32_t)j;
            uint32_t theirs;
            memcpy(&theirs, msg + 4 + W_LEVELS + W_GEM_BYTES * n + 4 * j, 4);
            theirs = shared_collectible_bits(n, j, theirs);
            const uint32_t mine = psx_mod_read_word(a);
            const uint32_t missing = theirs & ~mine;
            if (!missing) continue;
            if ((uint32_t)n != here) {
                psx_mod_write_word(a, mine | theirs);
                ++s_bits_merged;
                continue;
            }
            for (int bit = 0; bit < 32; ++bit) {
                const int key = j * 32 + bit;
                if ((missing & (1u << bit)) && collect_saved_gem(key)) ++s_bits_merged;
            }
        }
    }
}

static int merge_orbs(unsigned n, uint8_t flags) {
    const uint8_t have = psx_mod_read_byte(W_LEVEL_ORBS + n);
    const uint8_t missing = flags & ~have;
    if (!missing) return 0;
    psx_mod_write_byte(W_LEVEL_ORBS + n, have | missing);
    psx_mod_write_byte(W_TOTAL_ORBS, (uint8_t)(psx_mod_read_byte(W_TOTAL_ORBS) + popcount8(missing)));
    if (n == W_TUNDRA_INDEX && (missing & (1u << W_ROCK_ORB))) remove_rock_orb();
    /* The challenge giver keeps its own "first win pending" word. Clear it
     * with the shared orb, or a repeat plays the award scene again. */
    static const uint8_t courses[] = {7, 14, 19, 24};
    for (unsigned i = 0; i < 4; ++i)
        if (n == courses[i] && (missing & 1)) psx_mod_write_word(0x80061970u + i * 0x58, 0);
    return 1;
}

/* The game keeps the total apart from the flags and only recounts it when a
 * save loads. Count the same way: beating Crush also sets a flag, but his
 * level has no talisman. */
static void sync_talisman_total(void) {
    uint32_t total = 0;
    for (uint32_t n = 0; n < W_LEVELS; ++n)
        if (psx_mod_read_byte(W_TALISMAN_LEVEL + n)) total += psx_mod_read_byte(W_TALISMANS + n) != 0;
    if (psx_mod_read_word(W_TOTAL_TALISMANS) != total) psx_mod_write_word(W_TOTAL_TALISMANS, total);
}

static void merge_progress(const uint8_t* msg) {
    ++s_prog_recv;
    /* the level we are in: by its index (level ids skip numbers, so
     * id - 10 is right for the first world only) */
    const uint32_t here = psx_mod_read_word(W_LEVEL_INDEX);
    for (int n = 0; n < W_LEVELS; ++n) {
        uint32_t theirs; memcpy(&theirs, msg + 4 + 4 * n, 4);
        const uint32_t a = W_LEVEL_GEMS + 4u * (uint32_t)n;
        const uint32_t mine = psx_mod_read_word(a);
        if ((uint32_t)n != here && theirs > mine && theirs <= 1000) {   /* not our level (see above); 400 gems at most */
            psx_mod_write_word(a, theirs);
            psx_mod_write_word(W_TOTAL_GEMS, psx_mod_read_word(W_TOTAL_GEMS) + (theirs - mine));
            ++s_prog_merged;
        }
        if (merge_orbs(n, msg[4 + 4 * W_LEVELS + n])) ++s_prog_merged;
        const uint8_t tal = msg[4 + 5 * W_LEVELS + n];
        if (tal && !psx_mod_read_byte(W_TALISMANS + (uint32_t)n)) {
            psx_mod_write_byte(W_TALISMANS + (uint32_t)n, tal);
            ++s_prog_merged;
        }
    }
    sync_talisman_total();
    merge_payments(msg + 4 + 6 * W_LEVELS);
}

/* All swimmers use one jump reservation. Elect one nearby simulator for
 * the whole pool, independent of which side a moving fish passes on. */
static int idol_school(const Player* me, const Player* others, int n) {
    if (s_count <= W_MOUTH) return me->slot;
    const uint32_t m = s_base + W_MOUTH * W_MOBY;
    const int32_t x = rd(m + 12), y = rd(m + 16), z = rd(m + 20);
    int slot = me->slot;
    int64_t best = INT64_MAX;
    for (int i = -1; i < n; ++i) {
        const Player* p = i < 0 ? me : &others[i];
        const int64_t d = dist2(p, x, y, z);
        /* Treat everyone at the pool as tied to avoid constant handoffs. */
        const int64_t rank = d <= 9000LL * 9000 ? 0 : d;
        if (rank < best || (rank == best && p->slot < slot)) {
            best = rank;
            slot = p->slot;
        }
    }
    return slot;
}

static int idol_flight(unsigned phase) { return phase == 5 || phase == 6; }

static int idol_send_fish(unsigned idx, unsigned phase, int slot) {
    return idol_flight(phase) ? idol_recent(s_puzzle.launched[idx], 180)
                              : slot == s_puzzle.school;
}

static int idol_accept_fish(unsigned idx, uint32_t m, unsigned incoming, int from, int slot) {
    const unsigned phase = psx_mod_read_byte(m + 0x48);
    /* The overlay consumes local flame contact at 80081194 next update.
     * Do not erase it with a swimmer snapshot or replay another Spyro's hit. */
    if (phase == 4 && (psx_mod_read_word(m + 0x18) & 0x10000)) return 0;
    if (!idol_flight(incoming)) return from == s_puzzle.school && !idol_flight(phase);
    if (idol_recent(s_puzzle.swallowed[idx], 45)) return 0;
    if (idol_flight(phase) && idol_recent(s_puzzle.launched[idx], 180)) {
        if (slot < from) return 0;
        s_puzzle.launched[idx] = 0;
    }
    return 1;
}

/* Who holds this object after hitting it from a distance, or -1. */
static int hit_holder(int i, const Player* me, const Player* others, int n_others) {
    if (i < 0 || i >= W_MAX_MOBYS || !s_hit[i].until || (int)(s_hit[i].until - s_frame) <= 0) return -1;
    if (s_hit[i].slot == me->slot) return me->slot;
    for (int k = 0; k < n_others; ++k) if (others[k].slot == s_hit[i].slot) return s_hit[i].slot;
    return -1;
}

/* The closest player owns an object, except while someone else holds it. */
static int we_own_moby(uint32_t m, const Player* me, const Player* others, int n_others) {
    const int holder = hit_holder((int)((m - s_base) / W_MOBY), me, others, n_others);
    if (holder >= 0) return holder == me->slot;
    return we_own(me, others, n_others, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14));
}

static void send_owned(const Player* me, const Player* others, int n_others) {
    static uint8_t msg[SPYRO_MP_MSG_MAX];
    int len = 0, count = 0;
    for (int i = 0; i < s_setup; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        const uint32_t type = moby_type(m);
        if (type == 1 || type == 200 || type == 0x78 || local_script_actor(i, type) ||
            gone_byte(m) || !tracked(i) || skelos_stale(i) || skelos_asleep(i) || cloud_held(i) || marsh_held(i) || robo_held(i) || metro_held(i)) continue;
        if (skelos_lizard(i) && !skelos_started(m)) continue; /* asleep, nothing to tell */
        if (breeze_mine(i) >= 0 && psx_mod_read_byte(m + 0x48) == 0x63) continue; /* exploding: goes in the message */
        const int share = skelos_share(i) || zephyr_falling(i);
        const uint32_t p = psx_mod_read_word(m);
        const int gone = i < s_count && !in_ram(p);
        const int32_t x = rd(m + 0x0C), y = rd(m + 0x10), z = rd(m + 0x14);
        const int boss = s_level == W_CRUSH && i == 0 && type == 143;
        /* A respawned player can own the old spawn while the survivor has
         * the only advanced path. Publish that path even outside our cell. */
        const int glacier_summary = glacier_shared(i, type) && type != 0x5A && s_frame % W_SUMMARY == 0;
        const int hit = hit_holder(i, me, others, n_others) == me->slot;
        /* The damage travels in the object. Let our own update read it, or whoever gets it
         * would count the hit too. If it never does, the object ignores damage or is out of
         * our update's reach. It goes once more with the damage, back to whoever is closest. */
        const int unread = hit && psx_mod_read_word(m + 0x18);
        if (unread && s_hit[i].until - s_frame > W_HIT_HOLD - 30) continue;
        if (!boss && !share && !hit && !glacier_shared(i, type) && dist2(me, x, y, z) > (int64_t)W_SYNC_DIST * W_SYNC_DIST) continue;
        if (s_level == 12 && type == W_IDOL_FISH) {
            if (!idol_send_fish(i, psx_mod_read_byte(m + 0x48), me->slot)) continue;
        } else if (!boss && !share && !glacier_summary) {
            const int plant = plant_ours(i, type), ours = plant < 0 ? shark_ours(i, type) : plant;
            if (ours < 0 ? !we_own_moby(m, me, others, n_others) : !ours) continue;
        }
        /* Share rescues via despawns only. Intermediate phases start a
         * camera, queue King Flippy and release the local controls. */
        if (s_level == W_AQUARIA && type == W_AQUARIA_SEAHORSE) continue;
        const int ai = gone ? 0 : s_ai_len[i];
        const uint32_t h = hash_object(m, ai);
        if (!glacier_summary && !share && !unread && h == s_sent_hash[i] && (moby_type(m) == 1 || ++s_sent_age[i] < W_RESEND)) continue;
        const int need = 4 + W_MOBY + ai;
        if (len && len + need > SPYRO_MP_MSG_MAX) {
            msg[1] = (uint8_t)count;
            if (spyro_mp_net_send_msg(msg, len)) ++s_stat_sent;
            len = 0;
        }
        if (!len) {
            msg[0] = 'W';
            len = 2;
            count = 0;
            put16(msg, &len, s_level);
            put32(msg, &len, s_base);
        }
        put16(msg, &len, (uint16_t)i);
        put16(msg, &len, (uint16_t)(ai | (gone ? 0x8000 : 0)));
        for (uint32_t off = 0; off < W_MOBY; off += 4) put32(msg, &len, psx_mod_read_word(m + off));
        for (int off = 0; off < ai; off += 4) {
            uint32_t word = psx_mod_read_word(p + (uint32_t)off);
            /* Send shield presence in place of the local sound handle. */
            if (boss && off == 0x40) word = psx_mod_read_word(p + 0x48) != 0;
            if (boss && off == 0x24) word = 0;
            put32(msg, &len, word);
        }
        ++count;
        if (unread) s_hit[i].until = 0;
        s_gone_sent += gone;
        ++s_sent_n[i];
        s_sent_hash[i] = h;
        s_sent_age[i] = 0;
    }
    if (len) {
        msg[1] = (uint8_t)count;
        if (spyro_mp_net_send_msg(msg, len)) ++s_stat_sent;
    }
}

static int test_mode(void) {
    static int v = -1;
    if (v < 0) { const char* e = getenv("SPYRO_MP_WORLD_LOG"); v = e && *e; }
    return v;
}

/* ---- Glimmer mole: local challenge, shared progress ---- */

static uint32_t glimmer_mole(void) {
    if (s_level != W_GLIMMER || !s_base || s_count <= (int)W_GLIMMER_MOLE_INDEX) return 0;
    const uint32_t m = s_base + W_GLIMMER_MOLE_INDEX * W_MOBY;
    if (moby_type(m) != W_GLIMMER_MOLE || gone_byte(m)) return 0;
    return m;
}

static uint32_t glimmer_lizard(uint32_t ai, uint32_t step) {
    if (step >= W_GLIMMER_STEPS) return 0;
    const uint32_t idx = psx_mod_read_word(ai + 0x38 + 4 * step);
    if (idx >= (uint32_t)s_count) return 0;
    const uint32_t m = s_base + idx * W_MOBY;
    return moby_type(m) == W_GLIMMER_LIZARD ? m : 0;
}

/* The mole's rock, or 0: it is spawned locally, so validate before use. */
static uint32_t glimmer_rock(uint32_t ai, uint32_t mole) {
    (void)mole;
    const uint32_t r = psx_mod_read_word(ai + 0x34);
    const uint32_t first = s_base + (uint32_t)s_count * W_MOBY;
    if (!in_ram(r) || r < first || (r - s_base) % W_MOBY || (r - s_base) / W_MOBY >= W_MAX_MOBYS) return 0;
    if (gone_byte(r) || moby_type(r) != W_GLIMMER_ROCK || psx_mod_read_byte(r + 0x3A) != W_GLIMMER_MOLE_INDEX) return 0;
    return r;
}

static uint16_t glimmer_waypoint(uint32_t ai) {
    const uint32_t route = psx_mod_read_word(ai + 0x30);
    return in_ram(route) ? rd16(route + 2) : 0;
}

static uint32_t glimmer_progress(uint32_t ai) {
    return ((uint32_t)psx_mod_read_byte(ai + 0x50) << 16) | glimmer_waypoint(ai);
}

/* openpete.log line for the Glimmer sync, only when the text for this key
 * changed: leaves evidence of an owner test without environment variables. */
enum { GN_SEND, GN_NOSEND, GN_RECV, GN_APPLY, GN_KEYS };
static void glimmer_note(int key, const char* fmt, ...) {
    static char last[GN_KEYS][256];
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (!s_self || !strcmp(last[key], line)) return;
    memcpy(last[key], line, sizeof line);
    g_mp_api->log(s_self, OP_MOD_LOG_INFO, "%s", line);
}

/* Kills a lizard without native effects (despawn_local skips local actors). */
static void glimmer_remove_lizard(int index) {
    if (index < 0 || index >= s_count) return;
    const uint32_t m = s_base + (uint32_t)index * W_MOBY;
    if (gone_byte(m)) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    mark_collected(index);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
}

static void glimmer_send_finished(void) {
    if (!s_glimmer.winner || s_level != W_GLIMMER || s_frame % 30) return;
    uint8_t msg[6] = { W_GLIMMER_MSG, 2, 0, 0 };
    memcpy(msg + 4, &s_level, 2);
    if (spyro_mp_net_send_msg(msg, sizeof msg)) glimmer_note(GN_SEND, "glimmer: finished sent");
}

/* Snapshot / walk payload: header, moby, AI. The rock pointer (AI +0x34) and
 * the teleport timer (AI +0x56) never travel. Returns the length. */
static int glimmer_build(uint8_t* msg, uint8_t kind, uint32_t mole, uint32_t ai) {
    int n = 0;
    msg[n++] = W_GLIMMER_MSG; msg[n++] = kind; msg[n++] = psx_mod_read_byte(ai + 0x50); msg[n++] = 0;
    put16(msg, &n, s_level); put16(msg, &n, glimmer_waypoint(ai));
    put16(msg, &n, (uint16_t)W_GLIMMER_AI_BYTES); put16(msg, &n, 0);
    for (uint32_t off = 0; off < W_MOBY; off += 4) put32(msg, &n, psx_mod_read_word(mole + off));
    for (uint32_t off = 0; off < W_GLIMMER_AI_BYTES; off += 4) put32(msg, &n, psx_mod_read_word(ai + off));
    /* moby +0x34 is left as is: its low half is our bucket (the receiver
     * never copies it), its high half is the type the receiver checks. */
    memset(msg + 12 + W_MOBY + 0x34, 0, 4);        /* AI +0x34: rock pointer */
    memset(msg + 12 + W_MOBY + 0x56, 0, 2);        /* AI +0x56: relocation timer */
    return n;
}

static void tick_glimmer(const Player* me, const Player* others, int n_others) {
    const uint32_t mole = glimmer_mole();
    if (!mole) return;
    const uint32_t ai = psx_mod_read_word(mole);
    if (!in_ram(ai)) return;
    const uint8_t step = psx_mod_read_byte(ai + 0x50);
    const uint8_t state = psx_mod_read_byte(mole + 0x48);
    const uint16_t wp = glimmer_waypoint(ai);
    const int32_t x = rd(mole + 0x0C), y = rd(mole + 0x10), z = rd(mole + 0x14);
    const uint32_t rock = glimmer_rock(ai, mole);
    if (state == s_glimmer.last_state && x == s_glimmer.last_x && y == s_glimmer.last_y &&
        z == s_glimmer.last_z && wp == s_glimmer.last_wp) {
        if (s_glimmer.still_frames < 0xFFFFu) ++s_glimmer.still_frames;
    } else {
        s_glimmer.last_state = state; s_glimmer.last_x = x; s_glimmer.last_y = y;
        s_glimmer.last_z = z; s_glimmer.last_wp = wp; s_glimmer.still_frames = 0;
    }
    /* a native hit of the sixth lizard: this client wins */
    if (step >= W_GLIMMER_STEPS && s_glimmer.last_step > 0 && s_glimmer.last_step < W_GLIMMER_STEPS &&
        !s_glimmer.finished) {
        s_glimmer.finished = 1;
        s_glimmer.winner = 1;
        if (test_mode_log()) test_log_line("glimmer won");
    }
    if (state != 2 && state != 21) s_glimmer.walker = 0;
    s_glimmer.last_step = step;
    glimmer_send_finished();
    if (test_mode_log() && s_frame % 60 == 0) {
        char line[240];
        snprintf(line, sizeof line, "glimmer mole state=%u anim=%u step=%u wp=%u timer=%u rock=%d hud=%u ctx=%u still=%u ai_len_scan=%u held=%u",
                 state, psx_mod_read_byte(mole + 0x3D), step, wp, rd16(ai + 0x56),
                 rock ? (int)((rock - s_base) / W_MOBY) : -1, psx_mod_read_word(W_GLIMMER_HUD),
                 psx_mod_read_word(W_GLIMMER_CONTEXT), s_glimmer.still_frames,
                 (unsigned)s_ai_len[W_GLIMMER_MOLE_INDEX], psx_mod_read_word(W_GLIMMER_HELD_ROCK));
        test_log_line(line);
    }
    /* The walk (and the wait at an intermediate stop) is copied like an enemy:
     * the closest player owns the mole and the others overwrite theirs. */
    if (!s_glimmer.finished && step >= 1 && step <= 5 && (state == 2 || state == 21) &&
        (!s_glimmer.walker || we_own(me, others, n_others, x, y, z))) {   /* or it walks here after our own talk */
        if (s_frame % W_EVERY) return;
        uint8_t wmsg[12 + W_MOBY + W_GLIMMER_AI_BYTES];
        const int wn = glimmer_build(wmsg, 3, mole, ai);
        if (spyro_mp_net_send_msg(wmsg, wn))
            glimmer_note(GN_SEND, "glimmer: walk sent step=%u wp=%u state=%u", step, wp, state);
        return;
    }
    /* At a stop the mole normally has its rock offered on the ground. The
     * snapshot sends AI +0x34 = 0 (native "no rock"), and the receiver
     * creates its own rock, so the rock never blocks a send. */
    const char* why = s_glimmer.finished ? "finished" :
                      (step < 1 || step > 5) ? "step" :
                      s_glimmer.still_frames < 60 ? "still" :
                      !(state == 0 || state == 2 || state == 21) ? "state" : NULL;
    if (why) {
        glimmer_note(GN_NOSEND, "glimmer: not sending (%s) step=%u wp=%u state=%u settled=%u", why, step, wp, state,
                     s_glimmer.still_frames >= 60);
        if (test_mode_log() && s_frame % 60 == 0) {
            char line[64];
            snprintf(line, sizeof line, "glimmer nosend reason=%s", why);
            test_log_line(line);
        }
        return;
    }
    if (s_frame % 30) return;
    uint8_t msg[12 + W_MOBY + W_GLIMMER_AI_BYTES];
    const int n = glimmer_build(msg, 1, mole, ai);
    if (!spyro_mp_net_send_msg(msg, n)) return;
    glimmer_note(GN_SEND, "glimmer: snapshot sent step=%u wp=%u state=%u", step, wp, state);
    if (test_mode_log()) {
        char line[96];
        snprintf(line, sizeof line, "glimmer send step=%u wp=%u state=%u", step, wp, state);
        test_log_line(line);
    }
}

static void glimmer_reject(int from, const char* reason, unsigned step, unsigned wp, uint32_t ai, unsigned lstate) {
    const uint32_t local = ai ? glimmer_progress(ai) : 0;
    glimmer_note(GN_APPLY, "glimmer: snapshot rejected (%s) from=%d step=%u wp=%u local_step=%u local_wp=%u lstate=%u held=%u",
                 reason, from, step, wp, local >> 16, local & 0xFFFFu, lstate, psx_mod_read_word(W_GLIMMER_HELD_ROCK));
    if (!test_mode_log()) return;
    char line[200];
    snprintf(line, sizeof line, "glimmer reject from=%d reason=%s step=%u wp=%u local_step=%u local_wp=%u lstate=%u",
             from, reason, step, wp, local >> 16, local & 0xFFFFu, lstate);
    test_log_line(line);
}

static void glimmer_apply(const uint8_t* msg, int len, int from, const Player* me, const Player* others, int n_others) {
    const int gameplay = me != NULL;
    uint16_t level;
    if (len < 6) return;
    memcpy(&level, msg + 4, 2);
    const unsigned rstep = msg[2];
    unsigned rwp = 0;
    if (len >= 8) { uint16_t w; memcpy(&w, msg + 6, 2); rwp = w; }
    glimmer_note(GN_RECV, "glimmer: snapshot received from=%d step=%u wp=%u kind=%u", from, rstep, rwp, msg[1]);
    if (level != s_level || level != W_GLIMMER) { glimmer_reject(from, "level", rstep, rwp, 0, 0); return; }
    if (s_glimmer.finished) return;
    const uint32_t mole = glimmer_mole();
    const uint32_t ai = mole ? psx_mod_read_word(mole) : 0;
    if (!mole || !in_ram(ai)) { glimmer_reject(from, "nomole", rstep, rwp, 0, 0); return; }
    const unsigned lstate = psx_mod_read_byte(mole + 0x48);
    if (msg[1] == 2) {
        if (psx_mod_read_byte(ai + 0x50) >= W_GLIMMER_STEPS) return;
        s_glimmer.finished = 1;
        for (uint32_t k = 0; k < W_GLIMMER_STEPS; ++k) {
            const uint32_t l = glimmer_lizard(ai, k);
            if (l) glimmer_remove_lizard((int)((l - s_base) / W_MOBY));
        }
        const uint32_t rock = glimmer_rock(ai, mole);
        if (rock && s_cpu) despawn_spawned(rock);
        psx_mod_write_byte(mole + 0x48, 1);
        wr16(ai + 0x56, 0);
        psx_mod_write_word(W_GLIMMER_HUD, 0);
        if (psx_mod_read_word(W_GLIMMER_CONTEXT) == 1) psx_mod_write_word(W_GLIMMER_CONTEXT, 0);
        glimmer_note(GN_APPLY, "glimmer: finished received from=%d", from);
        if (test_mode_log()) {
            char line[64];
            snprintf(line, sizeof line, "glimmer finished from=%d", from);
            test_log_line(line);
        }
        return;
    }
    const unsigned kind = msg[1];
    if ((kind != 1 && kind != 3) || !gameplay) return;
    uint16_t rlen;
    memcpy(&rlen, msg + 8, 2);
    const unsigned step = msg[2];
    if (len < 10 || rlen != W_GLIMMER_AI_BYTES || len != 12 + W_MOBY + W_GLIMMER_AI_BYTES ||
        step > 5 || step < 1) { glimmer_reject(from, "len", step, rwp, ai, lstate); return; }
    const uint16_t wp = (uint16_t)rwp;
    const uint8_t* mb = msg + 12;
    const uint8_t* ab = mb + W_MOBY;
    if ((uint32_t)(mb[0x36] | mb[0x37] << 8) != W_GLIMMER_MOLE) { glimmer_reject(from, "type", step, wp, ai, lstate); return; }
    const uint32_t remote = ((uint32_t)step << 16) | wp;
    const uint32_t local = glimmer_progress(ai);
    /* keep = same step: only the mole's pose moves, the local rock, lizards,
     * HUD and context stay. */
    int keep = 0;
    if (kind == 3) {
        if (remote < local) {
            if (s_frame % 60 == 0) glimmer_reject(from, "progress", step, wp, ai, lstate);
            return;
        }
        if (lstate == 7 || lstate == 10 || lstate == 11) { glimmer_reject(from, "state", step, wp, ai, lstate); return; }
        if ((lstate == 2 || lstate == 21) && we_own(me, others, n_others, rd(mole + 0x0C), rd(mole + 0x10), rd(mole + 0x14))) {
            if (s_frame % 60 == 0) glimmer_reject(from, "owner", step, wp, ai, lstate);
            return;
        }
        keep = step == (local >> 16);
    } else {
        /* Closes the walk at the lizard stop. A partner who has not seen it start
         * is also idle on the same waypoint, and must not cancel ours. */
        if (remote == local && (lstate == 2 || lstate == 21) && mb[0x48] == 0 && s_glimmer.walker == from + 1) keep = 1;
        else if (remote <= local) {
            if (s_frame % 60 == 0) glimmer_reject(from, "progress", step, wp, ai, lstate);
            return;
        }
        if (lstate == 7 || lstate == 10 || lstate == 11) { glimmer_reject(from, "state", step, wp, ai, lstate); return; }
    }
    /* A rock in Spyro's mouth must not be despawned, but the progress still
     * applies: keep the local rock (it can hit the next lizard). */
    const int keep_rock = keep || psx_mod_read_word(W_GLIMMER_HELD_ROCK) != 0;
    if (!s_cpu) return;
    const uint32_t local_rock_ptr = psx_mod_read_word(ai + 0x34);
    if (!keep_rock) {
        const uint32_t rock = glimmer_rock(ai, mole);
        if (rock) despawn_spawned(rock);
    }
    for (uint32_t off = 4; off < W_MOBY; off += 4) {
        if (off == 0x04 || off == 0x34) continue;
        uint32_t w; memcpy(&w, mb + off, 4);
        psx_mod_write_word(mole + off, w);
    }
    for (uint32_t off = 0; off < W_GLIMMER_AI_BYTES; off += 4) {
        if (off == 0x34 || (keep && off == 0x56)) continue;
        uint32_t w; memcpy(&w, ab + off, 4);
        psx_mod_write_word(ai + off, w);
    }
    psx_mod_write_word(ai + 0x34, keep_rock ? local_rock_ptr : 0);   /* the local rock stays */
    if (!keep) wr16(ai + 0x56, 0);
    const uint32_t route = psx_mod_read_word(ai + 0x30);
    if (in_ram(route)) wr16(route + 2, wp);
    if (!keep) {
        for (uint32_t k = 0; k < step; ++k) {
            const uint32_t l = glimmer_lizard(ai, k);
            if (l) glimmer_remove_lizard((int)((l - s_base) / W_MOBY));
        }
        const uint32_t cur = glimmer_lizard(ai, step);
        if (cur) psx_mod_write_byte(cur + 0x49, 1);
        psx_mod_write_word(W_GLIMMER_CONTEXT, 1);
        psx_mod_write_word(W_GLIMMER_HUD, step);
    }
    s_glimmer.still_frames = 0;
    if (kind == 3) s_glimmer.walker = from + 1;
    s_glimmer.last_step = (uint8_t)step;
    if (kind == 3) glimmer_note(GN_APPLY, "glimmer: walk applied from=%d step=%u wp=%u", from, step, wp);
    else glimmer_note(GN_APPLY, "glimmer: snapshot applied from=%d step=%u wp=%u", from, step, wp);
    if (test_mode_log() && kind == 1) {
        char line[128];
        snprintf(line, sizeof line, "glimmer apply from=%d step=%u wp=%u local_step=%u local_wp=%u",
                 from, step, wp, local >> 16, local & 0xFFFFu);
        test_log_line(line);
    }
}

/* The room exchanges completed stages and fish tallies. The camera, NPC
 * dialogue and terrain animation 8 advance on their own native clocks.
 * The lowest connected slot in the level resolves simultaneous catches. */
#define IDOL_BYTES 24
static uint32_t idol_mouth(void) {
    const uint32_t m = s_base + W_MOUTH * W_MOBY;
    if (s_level != 12 || !s_base || s_count <= 269 || moby_type(m) != 0x404 ||
        !in_ram(psx_mod_read_word(m)) || rd16(psx_mod_read_word(m) + 0x10) != 10) return 0;
    return m;
}

static void idol_receive(const uint8_t* msg, int from, int slot) {
    const uint32_t m = idol_mouth();
    if (!m || from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == slot) return;
    const uint32_t ai = psx_mod_read_word(m);
    uint32_t serial, hit;
    uint16_t idx;
    memcpy(&serial, msg + 4, 4);
    memcpy(&hit, msg + 8, 4);
    memcpy(&idx, msg + 12, 2);
    unsigned stages = msg[2] & 7;
    /* Let the last thrower's native NPC observe 99 before committing the
     * stage flag. Writing it early skips the vanilla reward relocation. */
    if ((unsigned)from == s_puzzle.leader && msg[23] == slot && msg[20] == 99 &&
        !(s_puzzle.stages & 2) && idol_recent(s_puzzle.hit_tick, 180))
        s_puzzle.final_throw = 1;
    if (s_puzzle.final_throw) stages &= ~2u;
    s_puzzle.stages |= stages;
    s_puzzle.active |= msg[3] & 1;
    s_puzzle.gates |= (msg[3] >> 1) & 0x1Fu;
    if ((unsigned)from == s_puzzle.leader) {
        if (s_puzzle.last_sync && (int32_t)(serial - s_puzzle.last_sync) <= 0) return;
        s_puzzle.last_sync = serial;
        if (msg[20] > 2 && msg[20] != 99) return;
        for (int i = 0; i < 6; ++i) if (msg[14+i] > 10) return;
        for (int i = 0; i < 6; ++i) {
            wr16(ai + 2*i, msg[14+i]);
        }
        psx_mod_write_byte(m + 0x49, msg[20]);
        wr16(ai + 0x0C, msg[21]);
        wr16(ai + 0x12, msg[22]);
        if (msg[20] == 99 && psx_mod_read_byte(m + 0x48)) {
            /* The vanilla completion path stops the controller before
             * the next update can treat 99 as a request to restart. */
            psx_mod_write_byte(m + 0x48, 0);
            wr16(ai + 0xE, 0);
        }
    } else if ((unsigned)slot == s_puzzle.leader && hit && hit != s_puzzle.last_hit[from] &&
               idx < s_count && s_puzzle.active && !(s_puzzle.stages & 2)) {
        s_puzzle.last_hit[from] = hit;
        const uint32_t fish = s_base + idx * W_MOBY, p = psx_mod_read_word(fish);
        if (moby_type(fish) != W_IDOL_FISH || !in_ram(p) || rd16(p) >= 6) return;
        const uint32_t tally = ai + 2 * rd16(p);
        if (!idol_recent(s_puzzle.swallowed[idx], 45) && rd16(tally) < 10)
            wr16(tally, rd16(tally) + 1);
        s_puzzle.swallowed[idx] = s_frame;
        s_puzzle.last_owner = (unsigned)from;
    }
}

static void idol_unlock(CPUState* cpu, unsigned index) {
    const uint32_t m = s_base + index * W_MOBY;
    if (moby_type(m) != 0x124 || psx_mod_read_byte(m + 0x48) != 0x60 ||
        psx_mod_read_byte(m + 0x49)) return;
    /* Native foreman hand-off at 0x8007F464. Restore its spatial link too. */
    psx_mod_write_byte(m + 0x4C, 0x20);
    psx_mod_write_byte(m + 0x48, 0);
    CPUState saved = *cpu;
    cpu->a0 = m;
    cpu->a1 = 1;
    g_mp_api->call(cpu, 0x80041538u);
    *cpu = saved;
}

static void idol_check_mouth(CPUState* cpu) {
    /* A stopped animation at frame zero is closed. Restart it once via
     * the native terrain path so meshes and collision advance together. */
    const uint32_t table = W_ANIM_LISTS + 6 * 8;
    const uint32_t count = psx_mod_read_word(table), list = psx_mod_read_word(table + 4);
    if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4 * count - 1)) return;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t entry = psx_mod_read_word(list + 4 * i);
        if (!in_ram(entry) || !in_ram(entry + 3) || psx_mod_read_byte(entry) != 8) continue;
        if ((psx_mod_read_byte(entry + 1) & 2) && !psx_mod_read_byte(entry + 2)) {
            CPUState saved = *cpu;
            cpu->a0 = 8;
            cpu->a1 = 0xFC;
            cpu->a2 = 0;
            g_mp_api->call(cpu, W_ANIM_FN);
            *cpu = saved;
        }
        return;
    }
}

/* A missed landing never times out in the overlay. Return only a fish
 * already falling below its destination to the native landing check.
 * The next update advances the route, releases audio and enters phase 3. */
static void idol_recover_jump(uint32_t fish) {
    const uint32_t ai = psx_mod_read_word(fish);
    if (!in_ram(ai) || !in_ram(ai + W_FISH_AI - 1) ||
        psx_mod_read_word(ai + 0x10) != s_puzzle.jump_slot) return;
    const uint32_t route = psx_mod_read_word(ai + 4), point = psx_mod_read_word(ai + 0xC);
    if (route != s_puzzle.jump_slot + 4 || !in_ram(route) || point >= rd16(route)) return;
    const uint32_t target = route + 12 + 16 * point;
    if (!in_ram(target) || !in_ram(target + 11)) return;
    const int32_t z = (int32_t)psx_mod_read_word(fish + 0x14);
    const int32_t goal = (int32_t)psx_mod_read_word(target + 8);
    if ((int64_t)z >= (int64_t)goal - 0x1000 ||
        (z >= 0 && (int16_t)rd16(ai + 0x18) >= 0)) return;
    for (unsigned off = 0; off < 12; off += 4)
        psx_mod_write_word(fish + 12 + off, psx_mod_read_word(target + off));
    wr16(ai + 0x16, 0);
    wr16(ai + 0x18, 0);
    if (getenv("SPYRO_MP_IDOL_LOG"))
        g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol recovered fish=%u z=%d waypoint=%u",
                      (fish - s_base) / W_MOBY, z, point);
}

/* A second start closes an open gate. Replicate openings, never toggles.
 * The workers can swap assignments, so read their current animation IDs.
 * A finished worker also recovers a closed gate after a missed transition. */
static void idol_gates(CPUState* cpu) {
    unsigned finished = 0;
    for (unsigned i = 204; i <= 208; ++i) {
        const uint32_t worker = s_base + i * W_MOBY;
        if (moby_type(worker) != 0x11C || psx_mod_read_byte(worker + 0x48) != 0x5F) continue;
        const uint32_t ai = psx_mod_read_word(worker);
        if (!in_ram(ai) || (ai & 3) || !in_ram(ai + 0x13)) continue;
        const unsigned id = psx_mod_read_word(ai + 0x10);
        if (id < 5) finished |= 1u << id;
    }
    s_puzzle.gates |= finished;
    const uint32_t table = W_ANIM_LISTS + 6 * 8;
    const unsigned count = psx_mod_read_word(table);
    const uint32_t list = psx_mod_read_word(table + 4);
    if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4 * count - 1)) return;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t e = psx_mod_read_word(list + 4 * i);
        if (!in_ram(e) || !in_ram(e + 3)) continue;
        const unsigned id = psx_mod_read_byte(e);
        if (id >= 5) continue;
        const unsigned bit = 1u << id;
        if (!(psx_mod_read_byte(e + 1) & 2) || psx_mod_read_byte(e + 2)) {
            s_puzzle.gates |= bit;
            continue;
        }
        if (!(s_puzzle.gates & bit)) continue;
        /* Native restore at 0x8007A900 resumes at frame 13. Each mesh
         * and collision track advances to its own stop (14 or 15). */
        const CPUState saved = *cpu;
        cpu->a0 = id;
        cpu->a1 = 0xFC;
        cpu->a2 = 0;
        g_mp_api->call(cpu, W_ANIM_FN);
        if (finished & bit) {
            cpu->a0 = id;
            cpu->a1 = 13;
            cpu->a2 = 0;
            g_mp_api->call(cpu, W_ANIM_FRAME);
        }
        *cpu = saved;
    }
}

/* An idol frees its worker by writing 10 to the worker's +0x49, once, in the
 * game that reads the hit (type 0x126, 0x8007FC40) or ends the death (0x11D,
 * 0x8007C35C and 0x8007CC98). Everyone else only receives the dying idol. When
 * another player is closer to the worker, their copy never gets the signal and
 * their snapshots undo it for the attacker: state 7 holds him for ever.
 * Repeat the signal here until the worker leaves. A worker whose gate is
 * already open takes the native restore (state 0x60). */
static void idol_free_workers(void) {
    for (unsigned k = 0; k < 5; ++k) {
        const unsigned bit = 1u << k;
        const uint32_t worker = s_base + (204 + k) * W_MOBY;
        const uint32_t ai = psx_mod_read_word(worker);
        if (moby_type(worker) != 0x11C || gone_byte(worker) || !in_ram(ai) || (ai & 3) || !in_ram(ai + 0x13)) continue;
        const uint32_t index = psx_mod_read_word(ai), id = psx_mod_read_word(ai + 0x10);
        if (index >= (uint32_t)s_count || id >= 5) continue;
        const uint32_t idol = s_base + index * W_MOBY;
        const int gone = gone_byte(idol);
        if (!gone && !(moby_type(idol) == 0x126 && psx_mod_read_byte(idol + 0x48) == 4)) {
            s_puzzle.captive |= bit;
            s_puzzle.freed &= ~bit;
            continue;
        }
        const unsigned state = psx_mod_read_byte(worker + 0x48);
        if (state >= 0x59 && state != 0x63) {   /* on his way, or done */
            s_puzzle.captive &= ~bit;
            continue;
        }
        /* Idle beside an idol that was already gone on load: 0x8007A7A8 restores him. */
        if (!state && (!(s_puzzle.captive & bit) || (s_puzzle.gates & (1u << id)))) continue;
        if (s_puzzle.gates & (1u << id)) {
            if (!gone) continue;
            psx_mod_write_byte(worker + 0x49, 0);
            psx_mod_write_byte(worker + 0x48, 0x60);
        } else {
            psx_mod_write_byte(worker + 0x49, 10);
        }
        if (!(s_puzzle.freed & bit))
            g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol worker %u freed: state=%x idol=%u gone=%d gates=%02x",
                          204 + k, state, index, gone, s_puzzle.gates);
        s_puzzle.freed |= bit;
    }
}

static void idol_sync(CPUState* cpu, int slot) {
    const uint32_t m = idol_mouth();
    if (!m) return;
    idol_gates(cpu);
    idol_free_workers();
    const uint32_t ai = psx_mod_read_word(m);
    for (unsigned i = 0; i < 3; ++i)
        if (psx_mod_read_byte(W_IDOL_FLAGS + i)) s_puzzle.stages |= 1u << i;
    if (psx_mod_read_byte(m + 0x48) == 1) s_puzzle.active = 1;
    if (s_puzzle.active) s_puzzle.stages |= 1;
    if (s_puzzle.stages & 2) s_puzzle.stages |= 1;
    for (unsigned i = 0; i < 3; ++i)
        if (s_puzzle.stages & (1u << i)) psx_mod_write_byte(W_IDOL_FLAGS + i, 1);
    /* +0x49 retires the previous NPC. Only the native hand-off should
     * set it, after the player has had a chance to finish the dialogue. */
    if ((s_puzzle.stages & 1) && !(s_puzzle.stages & 2)) {
        idol_unlock(cpu, W_FOREMAN);
    }
    if (s_puzzle.stages & 2) {
        if (!(s_puzzle.stages & 4)) idol_unlock(cpu, 269);
    } else if (s_puzzle.active && psx_mod_read_byte(m + 0x49) != 99) {
        psx_mod_write_byte(m + 0x48, 1);
        if (rd16(ai + 0xE) == 2) idol_check_mouth(cpu);
        const uint32_t npc = psx_mod_read_word(s_base + W_FOREMAN * W_MOBY);
        if (in_ram(npc) && psx_mod_read_byte(npc) == 4) psx_mod_write_byte(npc + 2, 2);
    }

    /* Rebuild the school's transient reservation from live swimmers.
     * Bit zero alone must not block a new jump after the last fish returns. */
    if (s_puzzle.jump_slot) {
        const uint32_t held = psx_mod_read_word(s_puzzle.jump_slot);
        uint32_t owner = 0;
        unsigned waiting = 0;
        int busy = 0;
        for (int i = 0; i < s_count; ++i) {
            uint32_t f = s_base + (unsigned)i * W_MOBY;
            if (moby_type(f) != W_IDOL_FISH) continue;
            unsigned phase = psx_mod_read_byte(f + 0x48);
            if (!idol_flight(phase)) s_puzzle.launched[i] = 0;
            if (phase == 4) idol_recover_jump(f);
            if (phase == 2) {
                ++waiting;
                if (!owner || (held & ~1u) == f) owner = f | 1u;
            }
            if (phase >= 3 && phase <= 8) busy = 1;
        }
        /* Each phase-2 fish checks the previous owner's pointer at
         * 0x80080C38, then writes its own at 0x80080F18. Two contenders
         * can keep each other waiting until the 1200-tick timeout.
         * Keep the current reservation and take the native timeout path
         * for duplicate waiters only. Never interrupt a running route. */
        if (!busy && waiting > 1) {
            for (int i = 0; i < s_count; ++i) {
                const uint32_t f = s_base + (unsigned)i * W_MOBY;
                if ((f | 1u) == owner || moby_type(f) != W_IDOL_FISH ||
                    psx_mod_read_byte(f + 0x48) != 2) continue;
                const uint32_t p = psx_mod_read_word(f);
                if (!in_ram(p) || (p & 3) || !in_ram(p + W_FISH_AI - 1) ||
                    psx_mod_read_word(p + 0x10) != s_puzzle.jump_slot) continue;
                if (getenv("SPYRO_MP_IDOL_LOG"))
                    g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol fish duplicate=%d timer=%u owner=%08x",
                                  i, rd16(p + 0x2C), owner);
                wr16(p + 0x2C, 0);
                psx_mod_write_byte(f + 0x48, 1);
            }
        }
        if (!busy && held != owner) {
            psx_mod_write_word(s_puzzle.jump_slot, owner);
            if (getenv("SPYRO_MP_IDOL_LOG"))
                g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol fish turn %08x -> %08x", held, owner);
        }
    }
    if (s_frame % 5) return;
    uint8_t msg[IDOL_BYTES] = {'I','S', (uint8_t)s_puzzle.stages,
                               (uint8_t)(s_puzzle.active | (s_puzzle.gates << 1))};
    memcpy(msg + 4, &s_frame, 4);
    if (idol_recent(s_puzzle.hit_tick, 35)) {
        memcpy(msg + 8, &s_puzzle.hit_tick, 4);
        memcpy(msg + 12, &s_puzzle.hit_index, 2);
    }
    for (int i = 0; i < 6; ++i) msg[14+i] = (uint8_t)rd16(ai + 2*i);
    msg[20] = psx_mod_read_byte(m + 0x49);
    msg[21] = (uint8_t)rd16(ai + 0x0C);
    msg[22] = (uint8_t)rd16(ai + 0x12);
    msg[23] = (uint8_t)s_puzzle.last_owner;
    if (getenv("SPYRO_MP_IDOL_LOG") && !(s_frame % 120))
        g_mp_api->log(s_self, OP_MOD_LOG_INFO, "idol slot=%d leader=%u stages=%u active=%u mouth=%u score=%u penalty=%u",
            slot, s_puzzle.leader, msg[2], msg[3], rd16(ai + 14),
            msg[14]+msg[15]+msg[16]+msg[17], msg[18]+msg[19]);
    spyro_mp_net_send_msg(msg, sizeof msg);
}

static int teleport_enabled(void) {
    return spyro_mp_room_cheats() & MP_TELEPORT;
}

static void teleport_to(const Player* dest) {
    /* Release the previous area's scripted camera and re-enter normal follow. */
    psx_mod_write_word(W_SPYRO_ADDR, (uint32_t)dest->x);
    psx_mod_write_word(W_SPYRO_ADDR + 4, (uint32_t)dest->y);
    psx_mod_write_word(W_SPYRO_ADDR + 8, (uint32_t)dest->z);
    CPUState saved = *s_cpu;
    s_cpu->a0 = s_cpu->a1 = 0;
    g_mp_api->call(s_cpu, 0x8001F1E4u);
    s_cpu->a0 = 0;
    g_mp_api->call(s_cpu, 0x800216D8u);
    *s_cpu = saved;
}

static int named_slot(const SpyroMpPeer* peers, int n, const char* name) {
    int slot = -1;
    for (int i = 0; i < n; ++i) {
        if (_stricmp(peers[i].name, name)) continue;
        if (slot >= 0) return -2;
        slot = peers[i].slot;
    }
    return slot;
}

static const Player* find_player(int slot, const Player* me, const Player* others, int n) {
    if (slot == me->slot) return me;
    for (int i = 0; i < n; ++i) if (others[i].slot == slot) return others + i;
    return NULL;
}

static void complete_level(int gems, int orbs) {
    if (!(spyro_mp_room_cheats() & MP_COMPLETE)) {
        spyro_mp_feedback(spyro_mp_tr("The host has disabled Complete Cmd."));
        return;
    }
    const unsigned n = psx_mod_read_word(W_LEVEL_INDEX);
    if (n >= 29 || psx_mod_read_byte(W_LEVEL_IDS + n) != s_level) {
        spyro_mp_feedback(spyro_mp_tr("Wait for the level to load."));
        return;
    }
    const unsigned target = 100u * psx_mod_read_byte(W_LEVEL_TARGET + n);
    const uint8_t flags = psx_mod_read_byte(W_ORB_TARGET + n);
    if ((!gems || !target) && (!orbs || !flags)) {
        spyro_mp_feedback(spyro_mp_tr("No matching collectibles in this level."));
        return;
    }
    if (gems && target) {
        const uint32_t addr = W_LEVEL_GEMS + 4 * n;
        if (speedway_level(s_level)) {
            speedway_merge_victories(1u << ((s_level - W_OCEAN) / 10));
        } else {
            /* Check the whole map before changing anything. Non-gem bits
             * can belong to local scripts such as Glimmer's tutorial. */
            unsigned sum = psx_mod_read_word(addr);
            for (int key = 0; key < W_GEM_KEYS; ++key) {
                if (s_gem_colour[key] == W_NO_COLOUR) continue;
                const uint32_t bits = W_GEM_BITS + W_GEM_BYTES * n + key / 8;
                if (!(psx_mod_read_byte(bits) & (1u << (key % 8))))
                    sum += psx_mod_read_byte(W_GEM_VALUES + s_gem_colour[key]);
            }
            if (sum != target) {
                spyro_mp_feedback(spyro_mp_tr("Gem map incomplete. Try re-entering the level."));
                return;
            }
            for (int key = 0; key < W_GEM_KEYS; ++key) collect_saved_gem(key);
        }
        if (psx_mod_read_word(addr) != target) {
            spyro_mp_feedback(spyro_mp_tr("Finish the current attempt first."));
            return;
        }
        send_bits();
    }
    if (orbs) merge_orbs(n, flags);
    if (gems && orbs && s_level % 10 >= 1 && s_level % 10 <= 4)
        psx_mod_write_byte(W_TALISMANS + n, 1);
    sync_talisman_total();
    send_progress();
    spyro_mp_feedback(spyro_mp_tr(gems && orbs ? "Level collectibles complete." :
                      gems ? "All level gems collected." : "All level orbs collected."));
}

static void cheat_command(char* line, const Player* me, const Player* others, int n) {
    if (!strcmp(line, "/complete") || !strcmp(line, "/allgems") || !strcmp(line, "/allorbs")) {
        complete_level(strcmp(line, "/allorbs") != 0, strcmp(line, "/allgems") != 0);
        return;
    }
    char* args = strchr(line, ' ');
    if (!args) args = line + strlen(line);
    while (*args == ' ') ++args;
    size_t size = strlen(args);
    while (size && args[size - 1] == ' ') args[--size] = 0;
    if (!strncmp(line, "/speed", 6)) {
        if (!(spyro_mp_room_cheats() & MP_SPEED)) {
            spyro_mp_feedback(spyro_mp_tr("The host has disabled /speed."));
            return;
        }
        char* end;
        double value = strtod(args, &end);
        if (*end || !(value >= 0.1 && value <= 10)) {
            spyro_mp_feedback(spyro_mp_tr("Use /speed 0.1 to 10. Reset with /speed 1."));
            return;
        }
        spyro_mp_speed = value;
        char reply[64];
        snprintf(reply, sizeof reply, spyro_mp_tr("Speed %.4gx"), value);
        spyro_mp_feedback(reply);
        return;
    }
    if (!strncmp(line, "/ff", 3)) {
        if (!(spyro_mp_room_cheats() & MP_FLIGHT)) {
            spyro_mp_feedback(spyro_mp_tr("The host has disabled /ff."));
            return;
        }
        spyro_mp_free_flight = !spyro_mp_free_flight;
        spyro_mp_feedback(spyro_mp_tr(spyro_mp_free_flight ?
            "Free flight on. D-pad moves, Cross rises, Square sinks, R1 is faster. /ff again to land." :
            "Free flight off."));
        return;
    }
    if (!strncmp(line, "/fc", 3)) {
        if (!(spyro_mp_room_cheats() & MP_FREECAM)) {
            spyro_mp_feedback(spyro_mp_tr("The host has disabled /fc."));
            return;
        }
        const int on = !spyro_mp_freecam;
        spyro_mp_freecam_set(on);
        spyro_mp_feedback(spyro_mp_tr(spyro_mp_freecam != on ? "The camera is not available now." : on ?
            "Free camera on. WASD or left stick moves, mouse or right stick looks, Space or R1 rises, Shift or L1 sinks. /fc again to return." :
            "Free camera off."));
        return;
    }
    if (!teleport_enabled()) {
        spyro_mp_feedback(spyro_mp_tr("The host has disabled /tp."));
        return;
    }
    static SpyroMpPeer roster[SPYRO_MP_MAX_PLAYERS];
    const int count = spyro_mp_net_roster(roster, SPYRO_MP_MAX_PLAYERS);
    int src = me->slot, dst = named_slot(roster, count, args);
    if (!strcmp(args, "*")) {
        src = 255;
        dst = me->slot;
    } else if (dst == -1) {
        /* Try each boundary so names containing spaces also work. */
        for (char* p = args; *p; ++p) {
            if (*p != ' ') continue;
            *p = 0;
            int a = named_slot(roster, count, args), b = named_slot(roster, count, p + 1);
            *p = ' ';
            if (a < 0 || b < 0) continue;
            if (dst >= 0) { dst = -2; break; }
            src = a;
            dst = b;
        }
    }
    const Player* target = find_player(dst, me, others, n);
    if (!target || (src != 255 && !find_player(src, me, others, n))) {
        spyro_mp_feedback(spyro_mp_tr("Use unique names in this level. /tp NAME, /tp NAME NAME or /tp *"));
    } else if (src == me->slot) {
        teleport_to(target);
        spyro_mp_feedback(spyro_mp_tr("Teleported."));
    } else {
        const uint8_t msg[] = { 't', 'p', (uint8_t)s_level, (uint8_t)src, (uint8_t)dst };
        spyro_mp_feedback(spyro_mp_tr(spyro_mp_net_send_msg(msg, sizeof msg) ?
            "Teleport requested." : "Could not queue teleport."));
    }
}

/* One coach runs the match. Its phase also drives local zaps,
 * so publish the HUD and the three linked actors separately. All slots
 * below are encoded as slot + 1 (zero means no owner). */
#define HK_PRACTICE 3u  /* wire only. The native HUD stays off. */
#define HK_MODE  0x80066F30u
#define HK_US    0x80066FECu
#define HK_THEM  0x80067084u
#define HK_CLOCK 0x8006708Cu

typedef struct {
    uint32_t xyz[3];
    uint8_t pose[16]; /* animation, rotation, state and visibility */
} HockeyActor;

typedef struct {
    HockeyActor body;
    uint32_t velocity[3];
    uint16_t timer, angle, cooldown;
    uint8_t collision[2];
} HockeyPuck;

typedef struct {
    uint8_t tag, kind, owner, carrier;
    uint32_t match, tick;
    HockeyPuck puck;
} HockeyInput;

typedef struct {
    HockeyInput frame;
    uint8_t mode, us, them, scorer;
    uint32_t clock;
    HockeyActor rink[3];
    uint32_t motion[3][4];
    uint8_t goal[2], round, turn; /* turn: times the match changed hands without a goal */
} HockeyState;

typedef struct {
    uint32_t coach, rink[3], puck;
} HockeyLinks;

static struct {
    unsigned owner, match, last, carrier, touch, claim, retries, hit;
    unsigned seen[SPYRO_MP_MAX_PLAYERS], input[SPYRO_MP_MAX_PLAYERS];
    unsigned cpu_state, end_retries, shooter, round, offer_until;
    unsigned turn, lost;          /* lost: since when the owner is gone */
    unsigned quit, quits, left;   /* the owner said it left; we say so; when we did */
    HockeyState last_state;       /* what the owner last told us */
    HockeyState offer;
    HockeyInput shot;
    HockeyState idle;
} hk;

static void hockey_reset(void) {
    memset(&hk, 0, sizeof hk);
    hockey_remote = hockey_practice = 0;
}

static uint32_t hockey_coach(void) {
    if (s_level != W_COLOSSUS || s_count <= 22 || !s_base) return 0;
    uint32_t m = s_base + 19 * W_MOBY;
    uint32_t ai = psx_mod_read_word(m);
    if (moby_type(m) != W_COLOSSUS_MONK || !in_ram(ai) ||
        !in_ram(ai + 0x6C) || psx_mod_read_byte(ai) != 5) return 0;
    return m;
}

static int hockey_links(HockeyLinks* l) {
    l->coach = hockey_coach();
    if (!l->coach) return 0;
    uint32_t ai = psx_mod_read_word(l->coach);
    for (unsigned i = 0; i < 3; ++i) {
        unsigned idx = psx_mod_read_word(ai + 0x5C + i * 4);
        if (idx < 20 || idx > 22) return 0;
        uint32_t m = l->rink[i] = s_base + idx * W_MOBY;
        if (moby_type(m) != (i == 2 ? W_HOCKEY_OPPONENT : W_HOCKEY_GOALIE) ||
            !in_ram(psx_mod_read_word(m))) return 0;
    }
    l->puck = psx_mod_read_word(ai + 0x68);
    return in_ram(l->puck) && in_ram(l->puck + W_MOBY) &&
        moby_type(l->puck) == W_HOCKEY_PUCK && !gone_byte(l->puck) &&
        in_ram(psx_mod_read_word(l->puck));
}

static void hockey_actor(uint32_t m, HockeyActor* a, int write) {
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t p = m + 0xC + i * 4;
        if (write) psx_mod_write_word(p, a->xyz[i]);
        else a->xyz[i] = psx_mod_read_word(p);
    }
    for (unsigned i = 0; i < sizeof a->pose; ++i) {
        if (write) psx_mod_write_byte(m + 0x3C + i, a->pose[i]);
        else a->pose[i] = psx_mod_read_byte(m + 0x3C + i);
    }
}

static void hockey_puck(uint32_t m, HockeyPuck* p, int write) {
    uint32_t ai = psx_mod_read_word(m);
    hockey_actor(m, &p->body, write);
    for (unsigned i = 0; i < 3; ++i) {
        if (write) psx_mod_write_word(ai + 4*i, p->velocity[i]);
        else p->velocity[i] = psx_mod_read_word(ai + 4*i);
    }
    if (write) {
        wr16(ai + 0x10, p->timer);
        wr16(ai + 0x12, p->angle);
        wr16(ai + 0x14, p->cooldown);
        wr16(m + 0x4C, p->collision[0] | (p->collision[1] << 8));
    } else {
        p->timer = rd16(ai + 0x10);
        p->angle = rd16(ai + 0x12);
        p->cooldown = rd16(ai + 0x14);
        p->collision[0] = psx_mod_read_byte(m + 0x4C);
        p->collision[1] = psx_mod_read_byte(m + 0x4D);
    }
}

/* Native states 1, 6 and 2 attach to THIS Spyro or aim with THIS camera.
 * Keep a remote carry stationary between updates. The shooter supplies
 * state 3 after the native code has calculated the launch vector. */
static int hockey_held(unsigned state) {
    return state == 1 || state == 6 || state == 2;
}

static void hockey_project(uint32_t m, HockeyPuck p, int held) {
    if (held) {
        p.body.pose[12] = 0;
        p.body.pose[13] = 4;
        p.timer = 120;
        p.cooldown = 0;
        memset(p.velocity, 0, sizeof p.velocity);
    }
    hockey_puck(m, &p, 1);
}

/* AI +8 and +C are local pointers to the puck and the setup copy.
 * The skater uses +1C..28 for knockback. Goalies use +28..30. */
static void hockey_rink(const HockeyLinks* l, HockeyState* s, int write) {
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t ai = psx_mod_read_word(l->rink[i]);
        hockey_actor(l->rink[i], &s->rink[i], write);
        for (unsigned j = 0; j < (i == 2 ? 4u : 3u); ++j) {
            uint32_t addr = ai + (i == 2 ? 0x1C : 0x28) + 4*j;
            if (write) psx_mod_write_word(addr, s->motion[i][j]);
            else s->motion[i][j] = psx_mod_read_word(addr);
        }
        if (i < 2) {
            if (write) {
                psx_mod_write_byte(ai + 0x35, i ? s->us : s->them);
                psx_mod_write_byte(ai + 0x36, s->goal[i]);
            } else s->goal[i] = psx_mod_read_byte(ai + 0x36);
        }
    }
}

/* The guidebook merges per-level bits, but the live coach branches on
 * +49 before StartDialog. Only advance an idle coach, never a conversation
 * or the local goal/reward sequence. */
static unsigned hockey_stage(void) {
    unsigned bits = psx_mod_read_byte(W_LEVEL_ORBS + 3) & 3;
    return bits & 2 ? 7 : bits & 1 ? 4 : 0;
}

static void hockey_progress(void) {
    unsigned stage = hockey_stage();
    if (!stage) return;
    uint32_t coach = hockey_coach();
    if (!coach || psx_mod_read_byte(coach + 0x48)) return;
    unsigned phase = psx_mod_read_byte(coach + 0x49);
    if (phase == 2 || phase == 5) return;
    if (phase < stage) psx_mod_write_byte(coach + 0x49, stage);

    /* StartDialog selects the prompt from AI +2 independently of phase.
     * Advance stale practice prompts to the versus invitation. Keep local
     * retry lines, the talk queue and the current answer untouched. */
    uint32_t ai = psx_mod_read_word(coach);
    unsigned prompt = psx_mod_read_byte(ai + 2);
    if (psx_mod_read_byte(ai + 3) == 17) {
        if (stage == 7 && prompt != 14)
            psx_mod_write_byte(ai + 2, 14);
        else if (stage == 4 && (prompt < 7 || prompt == 16))
            psx_mod_write_byte(ai + 2, 11);
    }
    unsigned bits = psx_mod_read_byte(W_LEVEL_ORBS + 3) & 3;
    /* StartDialog checks both challenge completion and reward collection. */
    const uint32_t flags[] = { 0x80067148u, 0x80066FF0u };
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t old = psx_mod_read_byte(flags[i]);
        if ((old & bits) != bits) psx_mod_write_byte(flags[i], old | bits);
    }
}

static int hockey_free_rink(const HockeyLinks* l) {
    return hockey_stage() == 7 && psx_mod_read_byte(l->coach + 0x49) == 7 &&
           !psx_mod_read_word(HK_MODE);
}

static void hockey_end(void) {
    hk.shooter = hk.offer_until = hk.lost = hk.quit = 0;
    if (hockey_remote && !hockey_practice) {
        HockeyLinks l;
        if (hockey_links(&l)) {
            hockey_rink(&l, &hk.idle, 1);
            hockey_puck(l.puck, &hk.idle.frame.puck, 1);
            if (psx_mod_read_word(W_SPYRO_ADDR + 0x16C) == l.puck)
                psx_mod_write_word(W_SPYRO_ADDR + 0x20C, 0x10000200);
        }
        psx_mod_write_word(HK_MODE, 0);
    }
    hockey_practice = hockey_remote = hk.owner = hk.carrier = hk.claim = hk.retries = 0;
}

static int hockey_near(const Player* p, uint32_t coach) {
    return dist2(p, rd(coach + 12), rd(coach + 16), rd(coach + 20)) < 30000LL * 30000;
}

/* The height at 0x8007A7BC. The coach cancels the match of a player who
 * drops more than 256 below it. */
static int32_t hockey_floor(const HockeyLinks* l) {
    uint32_t p = psx_mod_read_word(psx_mod_read_word(l->rink[0]) + 0xC);
    if (in_ram(p)) p = psx_mod_read_word(p);
    return (in_ram(p) ? rd(p) : rd(l->rink[0] + 20)) + 0x164;
}

/* At the rink, coach included. The far goal is 32300 away from the coach. */
static int hockey_on_ice(const Player* p, const HockeyLinks* l) {
    const int64_t dx = (int64_t)p->x - rd(l->coach + 12), dy = (int64_t)p->y - rd(l->coach + 16);
    const int64_t dz = (int64_t)p->z - hockey_floor(l);
    return dz >= -200 && dz <= 2000 && dx * dx + dy * dy < 40000LL * 40000;
}

static int hockey_ice_others(const HockeyLinks* l, const Player* others, int n, unsigned owner) {
    int count = 0;
    for (int i = 0; i < n; ++i) count += (unsigned)others[i].slot + 1 != owner && hockey_on_ice(&others[i], l);
    return count;
}

/* The level is being loaded again under us. The native match is over here;
 * someone at the rink goes on with it and we follow like anyone else. */
static void hockey_reload(void) {
    if (hk.owner == (unsigned)spyro_mp_net_my_slot() + 1 && !hockey_remote) hockey_reset();
}

/* Whether the owner died, left the level or left the room. A pause or a
 * dialogue only delays its messages. */
static int hockey_owner_gone(int* paused) {
    SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    *paused = 0;
    if (hk.quit) return 1;
    for (int i = 0; i < n; ++i) {
        if ((unsigned)peers[i].slot + 1 != hk.owner) continue;
        *paused = peers[i].cur.game_state == 4;
        return peers[i].cur.level != W_COLOSSUS || peers[i].cur.game_state == 3;
    }
    return 1;
}

/* Take the match over from its last known state. As when a scorer takes it,
 * the native coach runs it from here. Returns 1 while the match can go on. */
static int hockey_adopt(const HockeyLinks* l, const Player* me, const Player* others, int n) {
    HockeyState* s = &hk.last_state;
    const unsigned self = me->slot + 1;
    if (hockey_practice || !s->mode || s->mode > 2 || s->frame.match != hk.match || s->them >= 5 ||
        (s->mode == 1 && !s->clock) || hockey_stage() >= (s->mode == 1 ? 4u : 7u)) return 0;
    if (!hk.lost) hk.lost = s_frame;
    const unsigned waited = s_frame - hk.lost;
    /* Goals move and film whoever runs the match, so it has to be a player at the rink. */
    if (!hockey_on_ice(me, l)) return waited < 180 && hockey_ice_others(l, others, n, hk.owner);
    for (int i = 0; i < n; ++i)
        if ((unsigned)others[i].slot + 1 != hk.owner && others[i].slot < me->slot &&
            hockey_on_ice(&others[i], l) && waited < 90) return 1;
    if (psx_mod_read_byte(l->coach + 0x48)) return waited < 180;
    /* A goal whose sequence did not finish has already been counted. Our
     * coach plays the sequence, which also puts everything back in place. */
    for (unsigned i = 0; i < 2; ++i) if (s->goal[i]) s->goal[i] = 1;
    hockey_rink(l, s, 1);
    if (!hockey_held(psx_mod_read_byte(l->puck + 0x48))) {
        const int held = hockey_held(s->frame.puck.body.pose[12]) || s->frame.carrier;
        hockey_project(l->puck, s->frame.puck, held);
        hk.carrier = s->frame.carrier && s->frame.carrier != hk.owner && s->frame.carrier != self ? s->frame.carrier : 0;
    } else hk.carrier = 0;
    psx_mod_write_word(HK_MODE, s->mode);
    psx_mod_write_word(HK_US, s->us);
    psx_mod_write_word(HK_THEM, s->them);
    psx_mod_write_word(HK_CLOCK, s->clock);
    psx_mod_write_word(psx_mod_read_word(l->coach) + 0x6C, s->clock);
    psx_mod_write_byte(l->coach + 0x49, s->mode == 1 ? 2 : 5);
    hockey_remote = hk.claim = hk.retries = hk.shooter = hk.offer_until = hk.lost = hk.quit = 0;
    hk.owner = self;
    hk.touch = s_frame;
    hk.end_retries = 6;
    ++hk.turn;
    memset(hk.input, 0, sizeof hk.input);
    return 1;
}

static void hockey_receive(const uint8_t* msg, int len, int from, const Player* me,
                           const Player* others, int n) {
    HockeyLinks l;
    if (!me || (unsigned)from >= SPYRO_MP_MAX_PLAYERS ||
        !find_player(from, me, others, n) || !hockey_links(&l)) return;
    HockeyState s = {0};
    if (len != sizeof s && len != sizeof s.frame) return;
    memcpy(&s, msg, len);
    HockeyInput* f = &s.frame;
    unsigned self = me->slot + 1, peer = from + 1;
    if (len == sizeof *f && f->kind == 'Q') {
        if (hockey_remote && hk.owner == peer && f->match == hk.match) hk.quit = 1;
        return;
    }
    if (len == sizeof *f) {
        if (hk.owner != self || f->owner != self || f->match != hk.match ||
            f->tick <= hk.input[from]) return;
        hk.input[from] = f->tick;
        if (f->kind == 'H') {
            uint32_t m = l.rink[2];
            if (hockey_practice || psx_mod_read_word(HK_MODE) == 2)
                psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000);
            return;
        }
        unsigned state = psx_mod_read_byte(l.puck + 0x48);
        if (hk.carrier ? hk.carrier != peer : hockey_held(state) || state == 5) return;
        if (f->kind == 'P' && hockey_held(f->puck.body.pose[12])) {
            hk.carrier = peer;
            hk.touch = s_frame;
            hockey_project(l.puck, f->puck, 1);
        } else if (f->kind == 'S' && f->puck.body.pose[12] == 3 && hk.carrier == peer) {
            hk.carrier = 0;
            hk.shooter = peer;
            hockey_project(l.puck, f->puck, 0);
        }
        return;
    }
    const int practice = s.mode == HK_PRACTICE;
    if (f->kind != 'R' || f->owner != peer || f->tick <= hk.seen[from] ||
        s.mode > HK_PRACTICE || f->carrier > SPYRO_MP_MAX_PLAYERS) return;
    if (practice) {
        if (!hockey_free_rink(&l) || s.scorer || s.round || s.clock ||
            (hk.owner && (!hockey_practice || hk.owner < peer))) return;
    } else if (hockey_practice || s.us > 5 || s.them > 5) return;
    hk.seen[from] = f->tick;
    if (s.round > 5 || s.scorer > SPYRO_MP_MAX_PLAYERS) return;
    if (!practice && hk.match == f->match && (s.round < hk.round || s.turn < hk.turn)) return;
    if (s.scorer && (!s.mode || !s.us || s.round != s.us || !s.goal[1] ||
        !hockey_remote || hk.owner != peer || hk.match != f->match || hk.round >= s.round)) return;
    if (!s.mode) {
        if (hk.owner == peer && hk.match == f->match) hockey_end();
        return;
    }
    /* Only simultaneous starters need a tie break. Once following a
     * match, a newcomer cannot displace it with a lower slot. */
    if (!practice && hk.owner && hk.owner != peer && (hockey_remote || hk.owner < peer) &&
        !(hockey_remote && hk.match == f->match && s.round > hk.round) &&
        !(hk.match == f->match && s.turn > hk.turn)) return;
    if (s.clock > 7200 || f->puck.body.pose[12] > 0x60) return;
    for (unsigned i = 0; i < 3; ++i)
        if (s.rink[i].pose[12] >= 0x63) return;
    if (hk.match != f->match || hk.owner != peer) hk.claim = hk.retries = 0;
    if (!practice && !hockey_remote) {
        if (hk.match != f->match) {
            hockey_rink(&l, &hk.idle, 0);
            hockey_puck(l.puck, &hk.idle.frame.puck, 0);
        } else if (hk.owner == self && !psx_mod_read_byte(l.coach + 0x48))
            psx_mod_write_byte(l.coach + 0x49, hockey_stage()); /* two took it over: this one yields */
    }
    hockey_practice = practice;
    hockey_remote = 1;
    hk.owner = s.scorer ? s.scorer : peer;
    hk.round = s.round;
    hk.turn = s.turn;
    hk.offer_until = hk.lost = hk.quit = 0;
    hk.last_state = s;
    hk.match = f->match;
    hk.last = s_frame;
    hk.carrier = f->carrier;
    if (!practice) {
        psx_mod_write_word(HK_MODE, s.mode);
        psx_mod_write_word(HK_US, s.us);
        psx_mod_write_word(HK_THEM, s.them);
        psx_mod_write_word(HK_CLOCK, s.clock);
    }
    hockey_rink(&l, &s, 1);
    hk.cpu_state = s.rink[2].pose[12];
    if (s.scorer == self) {
        /* Let the local coach consume the native goal latch. This also
         * selects the winning dialogue and orb without replaying a zap. */
        uint32_t ai = psx_mod_read_word(l.coach);
        hockey_project(l.puck, f->puck, 0);
        psx_mod_write_word(ai + 0x6C, s.clock);
        psx_mod_write_byte(l.coach + 0x49, s.mode == 1 ? 2 : 5);
        hockey_remote = hk.claim = hk.retries = hk.carrier = 0;
        hk.shooter = self;
        hk.end_retries = 6;
        memset(hk.input, 0, sizeof hk.input);
        return;
    }
    if (hk.carrier == self && hk.claim) hk.claim = s_frame;
    if (hk.claim && (!hk.carrier || hk.carrier == self) && s_frame - hk.claim < 30) return;
    if (hk.claim && psx_mod_read_word(W_SPYRO_ADDR + 0x16C) == l.puck)
        psx_mod_write_word(W_SPYRO_ADDR + 0x20C, 0x10000200);
    hk.claim = 0;
    if (!hk.retries) hockey_project(l.puck, f->puck, hk.carrier != 0);
}

static void hockey_tick(const Player* me, const Player* others, int n) {
    HockeyLinks l;
    if (!hockey_links(&l)) return;

    if (test_mode_log() && s_frame % 30 == 0) {
        char line[256];
        snprintf(line, sizeof line, "hockey owner=%u carrier=%u mode=%u goals=%u:%u clock=%u puck=%u xyz=%d,%d,%d cpu=%u",
            hk.owner, hk.carrier, psx_mod_read_word(HK_MODE), psx_mod_read_word(HK_US),
            psx_mod_read_word(HK_THEM), psx_mod_read_word(HK_CLOCK), psx_mod_read_byte(l.puck + 0x48),
            rd(l.puck + 12), rd(l.puck + 16), rd(l.puck + 20), psx_mod_read_byte(l.rink[2] + 0x48));
        test_log_line(line);
    }
    /* A player who comes back counts its messages from the start again. */
    for (unsigned slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!find_player(slot, me, others, n) && s_frame - hk.last > 5) hk.seen[slot] = 0;
    unsigned self = me->slot + 1;
    unsigned state = psx_mod_read_byte(l.puck + 0x48);
    unsigned mode = psx_mod_read_word(HK_MODE);
    unsigned phase = psx_mod_read_byte(l.coach + 0x49);
    /* Free practice has no starter. Only publish from the vicinity of
     * the ice. Concurrent publishers converge on the lowest active slot.
     * A spectator can take over without restoring the pre-match rink. */
    const int practice = n && hockey_free_rink(&l);
    const int nearby = practice && hockey_near(me, l.coach);
    if (hockey_practice && (!practice || (!hockey_remote && !nearby) ||
        (hockey_remote && (s_frame - hk.last > 60 || !find_player(hk.owner - 1, me, others, n)))))
        hockey_end();
    if (hockey_remote) {
        if (hk.offer_until && s_frame < hk.offer_until) {
            spyro_mp_net_send_msg(&hk.offer, sizeof hk.offer);
            return;
        }
        int paused = 0;
        if (hockey_owner_gone(&paused)) {
            if (hk.lost || hk.quit || s_frame - hk.last > 5) {
                if (!hockey_adopt(&l, me, others, n)) { hockey_end(); return; }
                if (hockey_remote) return;
                goto run;
            }
        } else if (s_frame - hk.last > (paused ? 1200u : 180u)) { hockey_end(); return; }
        HockeyInput f = { 'K', 'P', hk.owner, self, hk.match, s_frame, {0} };
        if (hk.cpu_state != 9 && psx_mod_read_byte(l.rink[2] + 0x48) == 9 && s_frame - hk.hit > 30) {
            hk.hit = s_frame;
            f.kind = 'H';
            spyro_mp_net_send_msg(&f, sizeof f);
            return;
        }
        if (hockey_held(state)) {
            hk.retries = 0;
            if (!hk.claim) hk.claim = s_frame;
            hockey_puck(l.puck, &f.puck, 0);
            spyro_mp_net_send_msg(&f, sizeof f);
        } else if (hk.claim) {
            hk.claim = 0;
            if (state == 3) {
                f.kind = 'S';
                hockey_puck(l.puck, &f.puck, 0);
                hk.shot = f;
                hk.retries = 6;
            }
        }
        if (hk.retries) {
            spyro_mp_net_send_msg(&hk.shot, sizeof hk.shot);
            --hk.retries;
        }
        return;
    }
run:
    state = psx_mod_read_byte(l.puck + 0x48);
    mode = psx_mod_read_word(HK_MODE);
    phase = psx_mod_read_byte(l.coach + 0x49);
    if (nearby && !hk.owner && !psx_mod_read_byte(l.coach + 0x48))
        hockey_practice = 1;
    int active = hockey_practice || (phase == 2 && mode == 1) || (phase == 5 && mode == 2);
    /* We left the ice or fell, and the coach called our match off. Whoever is
     * still playing goes on with it. */
    if (!active && hk.owner == self && !hk.quits && !mode && (phase == 3 || phase == 6) &&
        !hockey_on_ice(me, &l) && hockey_ice_others(&l, others, n, self)) {
        hk.owner = hk.carrier = hk.shooter = 0;
        hk.quits = 10;
        hk.left = s_frame;
    }
    if (hk.quits) {
        const HockeyInput f = { 'K', 'Q', self, 0, hk.match, s_frame, {0} };
        spyro_mp_net_send_msg(&f, sizeof f);
        --hk.quits;
        return;
    }
    if (!active && !hk.owner) {
        if (!mode && s_frame - hk.left > 90 && !psx_mod_read_byte(l.coach + 0x48)) {
            hockey_rink(&l, &hk.idle, 0);
            hockey_puck(l.puck, &hk.idle.frame.puck, 0);
        }
        return;
    }
    if (!hk.owner) {
        hk.owner = self;
        hk.match = s_frame;
        hk.round = hk.shooter = hk.turn = 0;
        memset(hk.input, 0, sizeof hk.input);
    }
    if (hk.carrier && s_frame - hk.touch > 45) hk.carrier = 0;
    HockeyState s = { .frame = { 'K', 'R', self, hockey_held(state) ? self : hk.carrier, hk.match, s_frame } };
    s.round = hk.round;
    s.turn = hk.turn;
    if (active) {
        s.mode = hockey_practice ? HK_PRACTICE : mode;
        /* Practice counters continue past five. Keep them on the goalies
         * without starting a challenge, camera handoff or reward. */
        s.us = hockey_practice ? psx_mod_read_byte(psx_mod_read_word(l.rink[1]) + 0x35)
                               : psx_mod_read_word(HK_US);
        s.them = hockey_practice ? psx_mod_read_byte(psx_mod_read_word(l.rink[0]) + 0x35)
                                 : mode == 2 ? psx_mod_read_word(HK_THEM) : 0;
        s.clock = mode == 1 ? psx_mod_read_word(HK_CLOCK) : 0;
        hockey_rink(&l, &s, 0);
        hk.end_retries = 6;
        hockey_puck(l.puck, &s.frame.puck, 0);
        if (hockey_held(state) || state == 5 || (state >= 0x5F && !s.goal[1])) hk.shooter = 0;
        /* The goalie updates after the coach. Transfer the one outstanding
         * goal before the next coach tick starts the camera. Repeat the
         * same snapshot until a newer round arrives from the scorer. */
        if (!hockey_practice && s.goal[1] == 1 && s.us > hk.round && hk.shooter && hk.shooter != self &&
            find_player(hk.shooter - 1, me, others, n) && !psx_mod_read_byte(l.coach + 0x48)) {
            s.round = hk.round = s.us;
            s.scorer = hk.owner = hk.shooter;
            hk.offer = hk.last_state = s;
            hk.offer_until = s_frame + 60;
            hk.last = s_frame;
            hk.shooter = 0;
            hockey_remote = 1;
            psx_mod_write_byte(l.coach + 0x49, hockey_stage());
        }
    }
    spyro_mp_net_send_msg(&s, sizeof s);
    if (!active && --hk.end_retries == 0) hockey_end();
}

/* Each statue contributes once, even when two players flame it on the
 * same tick. The professor and the flying spirit never travel as mobys. */
static const uint8_t statue_indices[] = {25,26,27,28,29,72,73,74,75,76};

static unsigned statue_count(unsigned mask) {
    return popcount8(mask & 255) + popcount8(mask >> 8);
}

static uint32_t professor_ai(void) {
    if (s_level != W_COLOSSUS || s_count <= 76 || !s_base) return 0;
    uint32_t m = s_base + W_PROFESSOR * W_MOBY, ai = psx_mod_read_word(m);
    if (moby_type(m) != W_PROFESSOR_TYPE || !in_ram(ai) || !in_ram(ai + 0x43) ||
        psx_mod_read_word(ai + 0x38) != W_STATUE_GHOST ||
        moby_type(s_base + W_STATUE_GHOST * W_MOBY) != 0x23) return 0;
    return ai;
}

/* Rank is the number of distinct burns known at the moment of a local
 * contribution. Concurrent final hits converge on the lower slot. */
static void statue_vote(unsigned rank, unsigned slot) {
    if (rank > s_statues.rank || (rank == s_statues.rank && slot < s_statues.finisher)) {
        s_statues.rank = rank;
        s_statues.finisher = slot;
    }
}

static void statue_send(void) {
    if (!s_statues.started || (psx_mod_read_byte(W_LEVEL_ORBS + 3) & 4)) return;
    uint8_t msg[12] = {'V', W_COLOSSUS, s_statues.mask, s_statues.mask >> 8,
                       s_statues.rank, s_statues.finisher};
    memcpy(msg + 8, &s_base, 4);
    spyro_mp_net_send_msg(msg, sizeof msg);
}

static void statue_receive(const uint8_t* msg) {
    uint32_t base;
    memcpy(&base, msg + 8, 4);
    unsigned mask = msg[2] | ((unsigned)msg[3] << 8);
    if (s_level != W_COLOSSUS || msg[1] != W_COLOSSUS || base != s_base ||
        mask > W_STATUE_ALL || msg[4] > statue_count(mask) ||
        msg[5] >= SPYRO_MP_MAX_PLAYERS || (!!msg[4] != !!mask)) return;
    s_statues.started = 1;
    s_statues.mask |= mask;
    statue_vote(msg[4], msg[5]);
}

static void statue_tick(unsigned slot, int sample) {
    uint32_t ai = professor_ai();
    if (!ai) return;
    uint32_t m = s_base + W_PROFESSOR * W_MOBY;
    unsigned phase = psx_mod_read_byte(m + 0x49), state = psx_mod_read_byte(m + 0x48);
    const int awarded = psx_mod_read_byte(W_LEVEL_ORBS + 3) & 4;
    if (sample) {
        /* Observe native hits before draining packets. A remote projection
         * already has its bit, so it can never become our contribution. */
        if (!phase || awarded) return;
        unsigned before = s_statues.mask, started = s_statues.started;
        s_statues.started = 1;
        for (unsigned j = 0; j < sizeof statue_indices; ++j) {
            uint32_t a = s_base + statue_indices[j] * W_MOBY;
            if (moby_type(a) == W_STATUE_TYPE && psx_mod_read_byte(a + 0x49) == 1)
                s_statues.mask |= 1u << j;
        }
        if (s_statues.mask != before)
            statue_vote(statue_count(s_statues.mask), slot);
        if (!started || before != s_statues.mask) statue_send();
        return;
    }
    if (!s_statues.started && !awarded) return;
    unsigned mask = awarded ? W_STATUE_ALL : s_statues.mask;
    unsigned count = statue_count(mask);
    unsigned prior = rd16(ai + 0x3C);
    if (count != prior) wr16(ai + 0x3C, count);
    for (unsigned j = 0; j < sizeof statue_indices; ++j) {
        if (!(mask & (1u << j))) continue;
        uint32_t a = s_base + statue_indices[j] * W_MOBY, p = psx_mod_read_word(a);
        if (moby_type(a) != W_STATUE_TYPE || !in_ram(p) || !in_ram(p + 11) ||
            psx_mod_read_word(p + 4) != W_PROFESSOR || psx_mod_read_byte(a + 0x49) == 1) continue;
        /* Replay just the colour fade. Injecting a hit here would increment
         * the counter again and launch the shared spirit on this client. */
        psx_mod_write_byte(a + 0x49, 1);
        wr16(p, 90);
        psx_mod_write_byte(a + 0x48, 3);
    }
    unsigned mode = psx_mod_read_word(W_COLOSSUS_MODE);
    if (awarded) {
        if (mode == 3) psx_mod_write_word(W_COLOSSUS_MODE, 0);
        if (!state && phase != 0x82) {
            psx_mod_write_byte(m + 0x49, 0x82);
            psx_mod_write_byte(ai + 2, 4);
            psx_mod_write_byte(0x80067148u, psx_mod_read_byte(0x80067148u) | 4);
            psx_mod_write_byte(0x80066FF0u, psx_mod_read_byte(0x80066FF0u) | 4);
        }
        return;
    }
    if (!phase) {
        /* Enable the flame test without starting states 20/21 or the zap. */
        psx_mod_write_byte(m + 0x49, 1);
        psx_mod_write_byte(s_base + W_STATUE_GHOST * W_MOBY + 0x49, 1);
    }
    if (mask == W_STATUE_ALL) {
        if (!s_statues.completed_at) {
            s_statues.completed_at = s_frame;
            wr16(ai + 0x40, 120);
        }
        /* The native completion check precedes the state dispatch, even
         * when the original speaker is still in the introduction. */
        if (phase != 0x82 && slot != s_statues.finisher) psx_mod_write_byte(m + 0x49, 1);
        else if (!state && phase != 0x82) psx_mod_write_byte(m + 0x49, 0x80);
    }
    if (!mode && state != 20 && state != 21) psx_mod_write_word(W_COLOSSUS_MODE, 3);
    if (!mode || mode == 3) psx_mod_write_word(W_STATUE_HUD, count);
    if (test_mode_log() && (prior != count || s_frame % 60 == 0)) {
        char line[160];
        snprintf(line, sizeof line, "statues mask=%03x count=%u native=%u state=%u phase=%u finisher=%u",
                 mask, count, prior, state, phase, s_statues.finisher);
        test_log_line(line);
    }
}

/* A distant plate may not run its AI at all. Restore the stopped open
 * frame on every track once, without replaying an already open door. */
static void resume_door_tracks(uint32_t id, unsigned open) {
    /* Setting the cursor and stopping skips the native collision update.
     * Resume each closed track independently. An open track would close
     * again if restarted along with the others. */
    for (unsigned l = 2; l <= 6; l += 2) {
        const uint32_t table = W_ANIM_LISTS + 8u * l;
        const uint32_t count = psx_mod_read_word(table), list = psx_mod_read_word(table + 4);
        if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4u * count - 1u)) continue;
        for (unsigned k = 0; k < count; ++k) {
            const uint32_t e = psx_mod_read_word(list + 4u * k);
            if (!in_ram(e) || !in_ram(e + 3) || psx_mod_read_byte(e) != id) continue;
            const uint8_t flags = psx_mod_read_byte(e + 1);
            const unsigned frame = psx_mod_read_byte(e + 2);
            if (!(flags & 2u) || frame == open) continue;
            psx_mod_write_byte(e + 1, (uint8_t)(flags & 0xFCu));
            if (test_mode_log()) {
                char line[112];
                snprintf(line, sizeof line, "level=%u door=%u list=%u resume=%u target=%u", s_level, id, l, frame, open);
                test_log_line(line);
            }
        }
    }
}

static void restore_sunny_door(uint32_t ai) {
    const uint32_t id = psx_mod_read_word(ai);
    if (id <= 2) resume_door_tracks(id, psx_mod_read_word(ai + 0x20) ? 10 : 0);
}

/* Sunny Beach plates: report which of them our Spyro stands on and hold
 * down the ones another player stands on. The native plate then opens and
 * closes its own door. AI +0x14 is a release delay counted down by the
 * frame delta (0x80037EF0 mode 4), so refreshing it keeps state 1. */
static void plate_tick(int n_others) {
    if (s_level != W_SUNNY || !s_plate_n) return;
    /* A checkpoint can restore the plate in state 1 before the terrain
     * loader resets its tracks. Reapply once after setup, even if the
     * actor never updates because Spyro respawned at the chef. */
    const unsigned tick = psx_mod_read_word(W_LEVEL_TICK);
    if (tick < s_plate_tick) s_plate_tick = 0;
    const int loaded = tick >= W_ANIM_QUIET && s_plate_tick < W_ANIM_QUIET;
    s_plate_tick = tick;
    const uint32_t ground = psx_mod_read_word(W_SPYRO_GROUND);
    const int counts = psx_mod_read_word(W_SPYRO_ADDR + 0x58) != 4;   /* the native test */
    uint8_t mine = 0;
    const uint8_t before = s_plate_latched;
    for (int k = 0; k < s_plate_n; ++k) {
        const uint32_t m = s_base + (uint32_t)s_plate_idx[k] * W_MOBY;
        const uint8_t bit = s_plate_bit[k];
        if (counts && ground == m) mine |= bit;
        if (!(s_plate_permanent & bit)) continue;
        const uint32_t ai = psx_mod_read_word(m);
        if (!in_ram(ai) || !in_ram(ai + 0x18)) continue;
        /* State 1 also means a Spyro is standing here. Only the native
         * +0x18 latch survives a release. Restore it after checkpoint
         * reloads and let the plate drive both terrain tracks locally. */
        if (psx_mod_read_byte(ai + 0x18) == 2) s_plate_latched |= bit;
        else if (s_plate_latched & bit) psx_mod_write_byte(ai + 0x18, 2);
    }
    if (n_others && before != s_plate_latched) send_level_events();
    if (n_others && (mine != s_plate_sent || (mine && s_frame % W_PLATE_REFRESH == 0))) {
        uint8_t msg[8] = { 'X', mine };
        memcpy(msg + 2, &s_level, 2);
        memcpy(msg + 4, &s_base, 4);
        if (spyro_mp_net_send_msg(msg, sizeof msg) || !mine) s_plate_sent = mine;
    }
    uint8_t remote = 0;
    for (int s = 0; s < SPYRO_MP_MAX_PLAYERS; ++s)
        if (s_plate_until[s] > s_frame) remote |= s_plate_from[s];
    for (int k = 0; k < s_plate_n; ++k) {
        const int latched = s_plate_latched & s_plate_bit[k];
        if (!((remote | s_plate_latched) & s_plate_bit[k])) continue;
        const uint32_t m = s_base + (uint32_t)s_plate_idx[k] * W_MOBY, ai = psx_mod_read_word(m);
        if (!in_ram(ai)) continue;
        const int released = psx_mod_read_byte(m + 0x48) == 0;
        if (latched && (loaded || released)) restore_sunny_door(ai);
        if (released) {   /* the native press, without its sound */
            const uint8_t pose = psx_mod_read_byte(m + 0x3D), next = psx_mod_read_byte(m + 0x3F);
            if (pose != 1) {
                psx_mod_write_byte(m + 0x40, 0x72);
                psx_mod_write_byte(m + 0x3D, 1);
                psx_mod_write_byte(m + 0x3F, 0);
                psx_mod_write_byte(m + 0x3C, pose);
                psx_mod_write_byte(m + 0x3E, next);
            }
            psx_mod_write_byte(m + 0x48, 1);
        }
        if (!latched && psx_mod_read_word(ai + 0x14) < W_PLATE_HOLD) psx_mod_write_word(ai + 0x14, W_PLATE_HOLD);
    }
}

/* Both damage functions, 0x8004055C and 0x8003DC64, get the object that does the damage at
 * sp+0x14 and OR it into +0x18 of what they hit. The copy of someone else's superflame shot
 * is only for show: what it touches here may be somewhere else on the shooter's screen.
 * Whoever fired holds what the shot hit, and the others follow it as if they stood closest. */
static void shot_damage(CPUState* cpu) {
    const uint32_t shot = in_ram(cpu->sp + 0x17) ? psx_mod_read_word(cpu->sp + 0x14) : 0;
    const uint32_t slot = s_base && shot >= s_base ? (shot - s_base) / W_MOBY : W_MAX_MOBYS;
    if (slot >= W_MAX_MOBYS || !in_ram(shot + W_MOBY - 1) || (shot - s_base) % W_MOBY ||
        (moby_type(shot) != W_SHOT_TYPE && !(s_level == W_AQUARIA && moby_type(shot) == W_BUBBLE_TYPE) &&
         !(s_level == W_RIPTO && moby_type(shot) == W_FIREBALL_TYPE))) {
        g_mp_api->base(cpu);
        return;
    }
    uint32_t damage[W_MAX_MOBYS];
    int n = 0;
    for (; n < W_MAX_MOBYS; ++n) {
        const uint32_t m = s_base + (uint32_t)n * W_MOBY;
        if (!in_ram(m + W_MOBY - 1) || (n >= s_count && psx_mod_read_byte(m + 0x48) == 0xFF)) break;
        damage[n] = psx_mod_read_word(m + 0x18);
    }
    g_mp_api->base(cpu);
    for (int i = 0; i < n; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY, now = psx_mod_read_word(m + 0x18);
        if (s_shot_seen[slot] == 2) { if (now != damage[i]) psx_mod_write_word(m + 0x18, damage[i]); }
        else if ((now & ~damage[i]) && i < s_setup) s_hit[i].news = 1;
    }
}

/* Tells the others what our shots hit:
 *   u8 'h', u8 n, u16 level, u32 moby array address, n x (u16 index, u8 turn) */
static void hit_tick(int slot, int n_others) {
    uint8_t msg[8 + 3 * 32] = { 'h' };
    int len = 2, count = 0;
    put16(msg, &len, s_level);
    put32(msg, &len, s_base);
    for (int i = 0; i < s_setup && count < 32; ++i) {
        if (!s_hit[i].news) continue;
        s_hit[i].news = 0;
        const int held = s_hit[i].until && (int)(s_hit[i].until - s_frame) > 0 && s_hit[i].slot == slot;
        s_hit[i].until = s_frame + W_HIT_HOLD;
        if (held && s_frame - s_hit[i].sent < 20) continue;
        if (!held) ++s_hit[i].turn;
        s_hit[i].slot = (uint8_t)slot;
        s_hit[i].sent = s_frame;
        put16(msg, &len, (uint16_t)i);
        msg[len++] = s_hit[i].turn;
        ++count;
    }
    msg[1] = (uint8_t)count;
    if (count && n_others) spyro_mp_net_send_msg(msg, len);
}

static void hit_receive(const uint8_t* msg, int len, int from) {
    uint16_t level, i;
    uint32_t base;
    memcpy(&level, msg + 2, 2);
    memcpy(&base, msg + 4, 4);
    if (level != s_level || base != s_base || len != 8 + 3 * msg[1] || from < 0 || from >= SPYRO_MP_MAX_PLAYERS) return;
    for (int k = 0; k < msg[1]; ++k) {
        memcpy(&i, msg + 8 + 3 * k, 2);
        if (i >= s_setup) continue;
        const uint8_t turn = msg[10 + 3 * k];
        const int later = (int8_t)(turn - s_hit[i].turn);
        /* Two hits that crossed on the way: the lowest slot keeps it, on every client. */
        if (s_hit[i].until && (int)(s_hit[i].until - s_frame) > 0 && (later < 0 || (!later && from > s_hit[i].slot))) continue;
        s_hit[i].slot = (uint8_t)from;
        s_hit[i].turn = turn;
        s_hit[i].until = s_frame + W_HIT_HOLD;
    }
}

/* Superflame shots are dynamic mobys, so moby streaming never carries them.
 * Announce each new local shot once with its position, angles and the first
 * eight AI bytes (s16 velocity x/y/z, lifetime at +7). Children of a shot
 * share its type but start with no velocity. */
static void shot_tick(int n_others) {
    for (int i = s_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        const uint32_t ai = psx_mod_read_word(m);
        const int fireball = s_level == W_RIPTO && moby_type(m) == W_FIREBALL_TYPE;
        const int bubble = fireball || (s_level == W_AQUARIA && moby_type(m) == W_BUBBLE_TYPE);
        if ((!bubble && moby_type(m) != W_SHOT_TYPE) || psx_mod_read_byte(m + 0x48) >= 0x80 ||
            psx_mod_read_byte(m + 0x3A) != 0xFF || !in_ram(ai) ||
            (bubble ? (!in_ram(ai + 19) || psx_mod_read_byte(m + 0x48) != 0)
                    : (!psx_mod_read_word(ai) && !(psx_mod_read_word(ai + 4) & 0xFFFF)))) {
            /* A copy that explodes is still a copy. */
            if (s_shot_seen[i] != 2 || psx_mod_read_byte(m + 0x48) >= 0x80 || psx_mod_read_byte(m + 0x3A) != 0xFF ||
                (moby_type(m) != W_SHOT_TYPE && !bubble)) s_shot_seen[i] = 0;
            continue;
        }
        if (s_shot_seen[i]) continue;
        s_shot_seen[i] = 1;
        if (!n_others || psx_mod_read_byte(m + 0x48) != 0) continue;   /* already exploding */
        uint8_t msg[W_BUBBLE_LEN] = { 'F' };
        int len = 2;
        put16(msg, &len, s_level);
        put32(msg, &len, s_base);
        for (uint32_t off = 0x0C; off < 0x18; off += 4) put32(msg, &len, psx_mod_read_word(m + off));
        put32(msg, &len, psx_mod_read_word(m + 0x44));
        /* Aquaria uses three words of velocity, a lifetime and spiral
         * phase, then the rotation used to rebuild velocity each frame. */
        for (int off = 0; off < (fireball ? 16 : bubble ? 20 : 8); off += 4)
            put32(msg, &len, psx_mod_read_word(ai + off));
        if (spyro_mp_net_send_msg(msg, len)) ++s_shot_sent;
    }
}

/* Spawn the shot through the level's own spawn function, then replace what
 * it took from our Spyro and camera. The shot's first update also tests the
 * line from itself to the local Spyro and explodes when blocked, so do that
 * update's trail setup here and mark it done (+0x49). The trail record and
 * sound handle stay local. */
static void shot_receive(const uint8_t* msg, int bubble) {
    const int fireball = s_level == W_RIPTO;    /* like a bubble, with one word less */
    const unsigned type = !bubble ? W_SHOT_TYPE : fireball ? W_FIREBALL_TYPE : W_BUBBLE_TYPE;
    const uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR);
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!s_cpu || !in_ram(fn) || !in_ram(slot) || !in_ram(limit) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return;
    CPUState* c = s_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = type;
    c->a1 = 0;
    g_mp_api->call(c, fn);
    const uint32_t m = c->v0;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    if (!in_ram(m) || m < s_base || (m - s_base) % W_MOBY || moby_type(m) != type) return;
    const uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai) || !in_ram(ai + (bubble ? 19 : 11))) return;
    const uint32_t index = (m - s_base) / W_MOBY;
    if (index < W_MAX_MOBYS) s_shot_seen[index] = 2;
    uint32_t w;
    for (int k = 0; k < 3; ++k) { memcpy(&w, msg + 8 + 4 * k, 4); psx_mod_write_word(m + 0x0C + 4u * (uint32_t)k, w); }
    memcpy(&w, msg + 20, 4); psx_mod_write_word(m + 0x44, w);
    for (int off = 0; off < (bubble ? (fireball ? 16 : 20) : 8); off += 4) {
        memcpy(&w, msg + 24 + off, 4);
        psx_mod_write_word(ai + off, w);
    }
    if (bubble) {
        /* No trail pointer or local line-of-sight test on a bubble. */
        ++s_shot_recv;
        return;
    }
    const uint32_t trail = psx_mod_read_word(ai + 8);
    if (in_ram(trail) && in_ram(trail + 0x0F)) {
        wr16(trail, 1);
        wr16(trail + 2, 1);
        for (int k = 0; k < 3; ++k) psx_mod_write_word(trail + 4 + 4u * (uint32_t)k, psx_mod_read_word(m + 0x0C + 4u * (uint32_t)k));
    }
    psx_mod_write_byte(m + 0x49, 1);
    ++s_shot_recv;
}

/* ---- homeworld portals ---------------------------------------------------- */

/* Moneybags or an NPC opens a portal in its own script, on the client that
 * paid or talked: the portal's moby goes to state 0 and byte +0x40 of its
 * scenery record becomes the distance it is drawn at, in 1024 units. The
 * other clients would only repeat it at the next load. Send those bytes. */
#define W_PORTAL_RECORDS 0x80066F00u
#define W_PORTAL_COUNT   0x80066FA8u
enum { PORTAL_BYTES = 0x44, PORTALS = 16, PORTAL_LEN = 8 + PORTALS };

static int portal_scene(uint8_t* seen) {
    const uint32_t records = psx_mod_read_word(W_PORTAL_RECORDS), n = psx_mod_read_word(W_PORTAL_COUNT);
    memset(seen, 0, PORTALS);
    if (s_level != 10 && s_level != 30 && s_level != W_TUNDRA) return 0;
    if (!n || n > PORTALS || !in_ram(records) || !in_ram(records + n * PORTAL_BYTES)) return 0;
    for (uint32_t k = 0; k < n; ++k) seen[k] = psx_mod_read_byte(records + k * PORTAL_BYTES + 0x40);
    return (int)n;
}

static void portal_tick(int n_others) {
    static uint8_t sent[PORTALS];
    uint8_t msg[PORTAL_LEN] = { 'Q' };
    const int n = portal_scene(msg + 8);
    if (!n || !n_others || (!memcmp(sent, msg + 8, PORTALS) && s_frame % W_SUMMARY)) return;
    msg[1] = (uint8_t)n;
    memcpy(msg + 2, &s_level, 2);
    memcpy(msg + 4, &s_base, 4);
    if (spyro_mp_net_send_msg(msg, sizeof msg)) memcpy(sent, msg + 8, PORTALS);
}

static void portal_receive(const uint8_t* msg) {
    uint8_t mine[PORTALS];
    const int n = portal_scene(mine);
    if (!n || msg[1] != n || psx_mod_read_word(W_LEVEL_TICK) < 60) return;
    for (int k = 0; k < n; ++k) {
        const uint32_t record = psx_mod_read_word(W_PORTAL_RECORDS) + (uint32_t)k * PORTAL_BYTES;
        if (mine[k] || !msg[8 + k]) continue;
        for (int i = 0; i < s_count; ++i) {
            const uint32_t m = s_base + (uint32_t)i * W_MOBY;
            if (moby_type(m) != W_LEVEL_PORTAL || psx_mod_read_byte(m + 0x48) != 1 ||
                abs(rd(m + 0x0C) - rd(record + 0x18)) > 700 || abs(rd(m + 0x10) - rd(record + 0x1C)) > 700) continue;
            psx_mod_write_byte(m + 0x48, 0);
            psx_mod_write_byte(record + 0x40, msg[8 + k]);
            /* Two speedways are opened by an NPC, who keeps it in a table
             * entry without a price that merge_payments leaves alone. */
            const uint8_t to = psx_mod_read_byte(record + 0x42);
            if (to == W_OCEAN) wr16(W_PAY_TABLE + 4u * 31 + 2, 1);
            if (to == W_METRO) wr16(W_PAY_TABLE + 4u * 32 + 2, 1);
            fprintf(stdout, "spyro-mp: portal to level %u opened by another player\n", to);
            fflush(stdout);
        }
    }
}

#include "spyro_mp_shores.h"
#include "spyro_mp_hurricos.h"

/* Sunny Beach. Group 1 is queried before Gromit's zap, potentially in
 * the same update as the last break. Wait for concurrent claims to settle. */
static void sunny_count(CPUState* cpu) {
    if (s_level == W_SKELOS && skelos_count(cpu)) return;
    if ((cpu->ra == 0x80079EACu || cpu->ra == 0x8007373Cu) && s_base && s_level == W_HURRICOS &&
        cpu->a0 == 1 && psx_mod_read_word(W_LEVEL_ADDR) == W_HURRICOS) {
        g_mp_api->base(cpu);
        if (cpu->ra == 0x8007373Cu) {
            /* The tower has a separate group query. Let its native timer
             * run only after both objectives and the last contributor settle. */
            if (!h_awarded() && (!storm.finish || s_frame - storm.finish < 15 ||
                psx_mod_read_word(W_LEVEL_TICK) < 60)) cpu->v0 = 1;
        } else h_reward_check(cpu);
        return;
    }
    int boxes = cpu->ra == 0x8007C418u && s_base && s_level == W_SUNNY &&
        cpu->a0 == 1 && psx_mod_read_word(W_LEVEL_ADDR) == W_SUNNY;
    g_mp_api->base(cpu);
    if (!boxes || cpu->v0) return;
    if (psx_mod_read_byte(W_LEVEL_ORBS + 6) & 1) {
        /* Progress may have arrived after the previous local tick. */
        psx_mod_write_byte(0x80067148u, psx_mod_read_byte(0x80067148u) | 1);
    } else if (!beach.complete || s_frame - beach.complete < 12 ||
               beach.winner != (unsigned)spyro_mp_net_my_slot()) cpu->v0 = 1;
}

static void sunny_vote(unsigned rank, unsigned slot) {
    if (rank > beach.rank || (rank == beach.rank && slot < beach.winner)) {
        beach.rank = rank;
        beach.winner = slot;
    }
}

static void sunny_boxes_tick(unsigned slot, int sample) {
    unsigned before = beach.mask;
    unsigned awarded = psx_mod_read_byte(W_LEVEL_ORBS + 6) & 1;
    for (unsigned j = 0; j < 7; ++j) {
        uint32_t m = s_base + sunny_boxes[j] * W_MOBY;
        if (moby_type(m) != 0xBA) continue;
        if (sample && despawned(m)) beach.mask |= 1u << j;
        if (!sample && !awarded && (beach.mask & (1u << j)) && !psx_mod_read_byte(m + 0x48))
            psx_mod_write_byte(m + 0x48, 1);
    }
    if (awarded) return;
    if (sample && before != beach.mask) sunny_vote(popcount8(beach.mask), slot);
    if (sample && beach.mask && (before != beach.mask || !(s_frame % 20))) {
        uint8_t msg[8] = {'V', W_SUNNY, beach.mask, beach.rank, beach.winner};
        spyro_mp_net_send_msg(msg, sizeof msg);
    }
    if (!sample && beach.mask == 127 && !beach.complete) beach.complete = s_frame;
    if (test_mode_log() && ((sample && before != beach.mask) ||
        (!sample && beach.complete && s_frame - beach.complete == 12))) {
        char line[128];
        snprintf(line, sizeof line, "sunny boxes slot=%u mask=%02x rank=%u finisher=%u",
            slot, beach.mask, beach.rank, beach.winner);
        test_log_line(line);
    }
}

/* Only the initiating chef runs the schedule, failure camera and reward.
 * Mirror dynamic turtles by sender index, never by local allocation order. */
typedef struct {
    uint32_t id, pos[3], rot;
    uint8_t state, scale, reserved[2];
} SunnyTurtle;

typedef struct {
    uint8_t tag, level, kind, count; /* kind: 0 round, 1 hit, 2 over, 3 handed to heir */
    uint32_t round, seq;
    uint8_t heir, phase, cursor, reserved;
    int16_t wait, spawn;             /* chef AI +0x48 and +0x4A */
    SunnyTurtle turtles[13];
} SunnyWave;
#define SUNNY_WAVE_HEAD ((int)offsetof(SunnyWave, turtles))

typedef struct {
    uint8_t tag, level, kind, state;
    uint32_t round, seq, id;
    uint16_t speed, angles, lift;
} SunnyHit;

static uint32_t sunny_turtle_ai(uint32_t m) {
    if (!m || m < s_base + s_count * W_MOBY || !in_ram(m + 0x57) ||
        moby_type(m) != 0xB3 || psx_mod_read_byte(m + 0x48) >= 128) return 0;
    uint32_t ai = psx_mod_read_word(m);
    return in_ram(ai) && in_ram(ai + 0x17) && psx_mod_read_word(ai) == s_base + 31 * W_MOBY &&
        !rd16(ai + 14) ? ai : 0;
}

static void sunny_remove(int j) {
    if (sunny_turtle_ai(beach.mirrors[j])) despawn_spawned(beach.mirrors[j]);
    beach.mirrors[j] = beach.ids[j] = beach.hit[j] = 0;
}

static uint32_t sunny_spawn(void) {
    uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR), next = psx_mod_read_word(W_SPAWN_NEXT);
    uint32_t limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(fn) || !in_ram(next) || !in_ram(limit) ||
        next < psx_mod_read_word(W_ARRAY_END) || next >= limit - W_MOBY) return 0;
    CPUState saved = *s_cpu;
    s_cpu->a0 = 0xB3;
    s_cpu->a1 = s_base + 31 * W_MOBY;
    g_mp_api->call(s_cpu, fn);
    uint32_t m = s_cpu->v0;
    *s_cpu = saved;
    if (!in_ram(m) || !in_ram(m + 0x57) || moby_type(m) != 0xB3) return 0;
    uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai) || !in_ram(ai + 0x17)) return 0;
    psx_mod_write_word(ai, s_base + 31 * W_MOBY);
    wr16(ai + 14, 0);
    psx_mod_write_byte(m + 0x4C, 28);
    psx_mod_write_byte(m + 0x4A, 40);
    return m;
}

static int sunny_hittable(unsigned state) {
    return state <= 1 || state == 4 || state == 5 || state == 11 || state == 15;
}

static unsigned sunny_wave(SunnyWave* wave, unsigned kind) {
    const uint32_t ai = psx_mod_read_word(s_base + 31 * W_MOBY);
    memset(wave, 0, sizeof *wave);
    wave->tag = 'T';
    wave->level = W_SUNNY;
    wave->kind = (uint8_t)kind;
    wave->round = beach.round;
    wave->seq = ++beach.seq;
    wave->phase = (uint8_t)psx_mod_read_word(ai + 0x94);
    wave->cursor = psx_mod_read_byte(ai + 0x42);
    wave->wait = (int16_t)rd16(ai + 0x48);
    wave->spawn = (int16_t)rd16(ai + 0x4A);
    if (kind != 2) for (int i = s_count; i < W_MAX_MOBYS && wave->count < 13; ++i) {
        uint32_t m = s_base + i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (!sunny_turtle_ai(m)) continue;
        SunnyTurtle* t = &wave->turtles[wave->count++];
        t->id = i;
        for (int k = 0; k < 3; ++k) t->pos[k] = psx_mod_read_word(m + 12 + 4*k);
        t->rot = psx_mod_read_word(m + 0x44);
        t->state = psx_mod_read_byte(m + 0x48);
        t->scale = psx_mod_read_byte(m + 0x4F);
    }
    return (unsigned)(SUNNY_WAVE_HEAD + wave->count * (int)sizeof(SunnyTurtle));
}

static void sunny_repeat(void) {
    if (!beach.repeat) return;
    --beach.repeat;
    spyro_mp_net_send_msg(beach.handover, beach.handover_len);
}

/* We die or walk out while someone else is at the pot. The round goes on
 * with them and we follow it. */
static int sunny_yield(int dying) {
    const int me = spyro_mp_net_my_slot();
    const uint32_t chef = s_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
    const unsigned others = me < 0 ? 0 : beach.arena & ~(1u << me);
    if (!beach.active || !others || psx_mod_read_byte(chef + 0x49) || !in_ram(ai) || !in_ram(ai + 0x94)) return 0;
    const unsigned phase = psx_mod_read_word(ai + 0x94);
    if (phase != 2 && phase != 6) return 0;
    unsigned heir = 0;
    while (!(others & (1u << heir))) ++heir;
    SunnyWave wave;
    beach.handover_len = (int)sunny_wave(&wave, 3);
    wave.heir = (uint8_t)(heir + 1);
    memcpy(beach.handover, &wave, sizeof wave);
    beach.repeat = 5; /* messages can get lost */
    beach.active = 0;
    if (dying) return 1; /* the checkpoint brings our chef and turtles back */
    for (int i = s_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = s_base + i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (sunny_turtle_ai(m)) despawn_spawned(m);
    }
    psx_mod_write_byte(ai + 0x43, 0);
    psx_mod_write_word(ai + 0x94, phase - 2);
    psx_mod_write_word(0x80066F30u, 0);
    beach.remote = heir + 1;
    beach.until = s_frame + 90;
    beach.round = beach.seq = 0;
    memset(beach.mirrors, 0, sizeof beach.mirrors);
    memset(beach.ids, 0, sizeof beach.ids);
    memset(beach.hit, 0, sizeof beach.hit);
    return 1;
}

/* The turtles we were shown become ours, with the chef's schedule as it was. */
static void sunny_adopt(void) {
    const uint32_t chef = s_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
    beach.remote = 0;
    if (!in_ram(ai) || !in_ram(ai + 0x94) || (beach.phase != 2 && beach.phase != 6)) return;
    for (int j = 0; j < 13; ++j) {
        const uint32_t m = beach.mirrors[j], a = sunny_turtle_ai(m);
        /* 3 and 13 are already safe. */
        if (a && (beach.states[j] == 3 || beach.states[j] == 13)) sunny_remove(j);
        else if (a) {
            wr16(a + 4, 0);
            wr16(a + 0x0A, 0x28);
            wr16(a + 0x16, 0);
            psx_mod_write_word(m + 0x18, 0);
            psx_mod_write_byte(m + 0x48, 0);
        }
        beach.mirrors[j] = beach.ids[j] = beach.hit[j] = 0;
    }
    psx_mod_write_byte(ai + 0x42, (uint8_t)beach.cursor);
    psx_mod_write_byte(ai + 0x43, 1);
    wr16(ai + 0x48, (uint16_t)beach.wait);
    wr16(ai + 0x4A, (uint16_t)beach.spawn);
    psx_mod_write_word(ai + 0x94, beach.phase);
    psx_mod_write_byte(chef + 0x49, 0);
    psx_mod_write_byte(chef + 0x48, 0);
    psx_mod_write_word(0x80066F30u, 1);
    beach.camera = 0;
}

static void sunny_arena(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t pot = s_base + 39 * W_MOBY;
    beach.arena = beach.present = 0;
    if (s_count <= 41 || moby_type(pot) != 0x125) return;
    for (int i = -1; i < n; ++i) {
        const int slot = i < 0 ? me->slot : peers[i].slot;
        int32_t at[3];
        if (slot < 0 || slot >= SPYRO_MP_MAX_PLAYERS || (i >= 0 && peers[i].cur.level != W_SUNNY)) continue;
        beach.present |= 1u << slot;
        if (i < 0 ? psx_mod_read_word(W_STATE_ADDR) == 3 : peers[i].cur.game_state == 3) continue;
        for (uint32_t c = 0; c < 3; ++c) {
            at[c] = rd(W_SPYRO_ADDR + 4 * c);
            if (i >= 0) memcpy(&at[c], peers[i].cur.block + 4 * c, 4);
        }
        const int64_t dx = (int64_t)at[0] - rd(pot + 12), dy = (int64_t)at[1] - rd(pot + 16);
        if ((int64_t)at[2] - rd(pot + 20) >= -1024 && dx * dx + dy * dy <= (int64_t)12288 * 12288) beach.arena |= 1u << slot;
    }
}

static void sunny_receive(const uint8_t* msg, int len, int from) {
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || s_count <= 41 || len < 4) return;
    if (len == 8 && msg[0] == 'V') {
        if (msg[2] > 127 || !msg[3] || msg[3] > popcount8(msg[2]) || msg[4] >= SPYRO_MP_MAX_PLAYERS) return;
        beach.mask |= msg[2];
        sunny_vote(msg[3], msg[4]);
        return;
    }
    if (msg[0] != 'T') return;
    if (msg[2] == 1 && len == sizeof(SunnyHit)) {
        SunnyHit h;
        memcpy(&h, msg, sizeof h);
        if (!beach.active || h.round != beach.round || h.seq <= beach.last_hit[from] ||
            h.id >= W_MAX_MOBYS || (h.state != 2 && h.state != 4) || h.speed > 200 || h.lift > 300) return;
        beach.last_hit[from] = h.seq;
        uint32_t m = s_base + h.id * W_MOBY, ai = sunny_turtle_ai(m);
        if (!ai || !sunny_hittable(psx_mod_read_byte(m + 0x48))) return;
        wr16(ai + 6, h.speed);
        wr16(ai + 8, h.angles);
        wr16(ai + 10, h.lift);
        psx_mod_write_byte(m + 0x48, h.state);
        return;
    }
    SunnyWave wave;
    if ((msg[2] != 0 && msg[2] != 2 && msg[2] != 3) || len < SUNNY_WAVE_HEAD || msg[3] > 13 ||
        len != SUNNY_WAVE_HEAD + (int)sizeof(SunnyTurtle) * msg[3] ||
        (beach.remote && beach.remote != (unsigned)from + 1)) return;
    memcpy(&wave, msg, len);
    if (beach.active) {
        /* Simultaneous starts can race the first packet. Yield before
         * the first bell rather than running two spawn schedules. */
        if (wave.kind || from >= spyro_mp_net_my_slot() || s_frame - beach.round > 45) return;
        uint32_t chef = s_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
        if (!in_ram(ai) || !in_ram(ai + 0x94)) return;
        psx_mod_write_byte(ai + 0x43, 0);
        psx_mod_write_word(ai + 0x94, psx_mod_read_word(ai + 0x94) == 6 ? 4 : 0);
        psx_mod_write_word(0x80066F30u, 0);
        beach.active = 0;
    }
    if (wave.round < beach.round && beach.remote) return;
    if (beach.remote && wave.round == beach.round && wave.seq <= beach.seq) return;
    if (wave.kind == 2) {
        if (beach.remote && wave.round == beach.round) {
            for (int j = 0; j < 13; ++j) sunny_remove(j);
            beach.remote = 0;
        }
        return;
    }
    if (wave.kind == 3 && (!beach.remote || !wave.heir || wave.heir > SPYRO_MP_MAX_PLAYERS)) return;
    beach.remote = from + 1;
    beach.until = s_frame + 90;
    beach.round = wave.round;
    beach.seq = wave.seq;
    beach.phase = wave.phase;
    beach.cursor = wave.cursor;
    beach.wait = (uint16_t)wave.wait;
    beach.spawn = (uint16_t)wave.spawn;
    for (int j = 0; j < 13; ++j) {
        if (j >= wave.count) { sunny_remove(j); continue; }
        SunnyTurtle* t = &wave.turtles[j];
        if (t->id >= W_MAX_MOBYS) continue;
        if (beach.ids[j] != t->id) sunny_remove(j);
        if (!sunny_turtle_ai(beach.mirrors[j])) beach.mirrors[j] = sunny_spawn();
        uint32_t m = beach.mirrors[j];
        if (!m) continue;
        beach.ids[j] = t->id;
        beach.states[j] = t->state;
        for (int k = 0; k < 3; ++k) psx_mod_write_word(m + 12 + 4*k, t->pos[k]);
        psx_mod_write_word(m + 0x44, t->rot);
        psx_mod_write_byte(m + 0x4F, t->scale);
        /* Never run the jump into the pot (state 12) on a spectator. */
        psx_mod_write_byte(m + 0x48, sunny_hittable(t->state) ? 0 : 6);
    }
    if (wave.kind == 3) {
        if (wave.heir == spyro_mp_net_my_slot() + 1) sunny_adopt();
        else {
            beach.remote = wave.heir;
            beach.round = beach.seq = 0;
        }
    }
}

/* The pot reads the challenge flag independently of the chef's schedule.
 * The chef's entry strips do not cover the arena around the pot. */
#define W_SUNNY_CONTEXT 0x80066F30u
static void sunny_release_camera(void) {
    if (!beach.camera) return;
    if (!beach.active && psx_mod_read_word(W_SUNNY_CONTEXT) == 1) {
        psx_mod_write_word(W_SUNNY_CONTEXT, 0);
        /* The pot can leave the update list before it clears its mode. */
        if (psx_mod_read_word(0x80067FECu) == 0x13 &&
            psx_mod_read_word(0x80067FF0u) == s_base + 39 * W_MOBY)
            psx_mod_write_word(0x80067FECu, 0);
    }
    beach.camera = 0;
}

static void sunny_camera(void) {
    const uint32_t pot = s_base + 39 * W_MOBY;
    const unsigned prior = beach.camera;
    int inside = 0;
    if (beach.remote && s_frame < beach.until && s_count > 39 &&
        moby_type(pot) == 0x125 && psx_mod_read_byte(pot + 0x48) < 0x80) {
        /* Cover all three spawn lanes, exclude the beach below and leave
         * a margin at the edge so a small step cannot toggle the camera. */
        const int64_t dx = (int64_t)rd(W_SPYRO_ADDR) - rd(pot + 12);
        const int64_t dy = (int64_t)rd(W_SPYRO_ADDR + 4) - rd(pot + 16);
        const int64_t dz = (int64_t)rd(W_SPYRO_ADDR + 8) - rd(pot + 20);
        const int radius = prior ? 13312 : 12288;
        inside = dz >= -1024 && dx * dx + dy * dy <= radius * radius;
    }
    if (inside && !psx_mod_read_word(W_SUNNY_CONTEXT)) {
        psx_mod_write_word(W_SUNNY_CONTEXT, 1);
        beach.camera = 1;
    } else if (!inside) sunny_release_camera();
    if (test_mode_log() && (prior != beach.camera || (beach.remote && s_frame % 60 == 0))) {
        char line[180];
        snprintf(line, sizeof line, "sunny camera remote=%u helper=%u pos=%d,%d,%d context=%u mode=%u target=%08x",
            beach.remote, beach.camera, rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8),
            psx_mod_read_word(W_SUNNY_CONTEXT), psx_mod_read_word(0x80067FECu), psx_mod_read_word(0x80067FF0u));
        test_log_line(line);
    }
}

static void sunny_tick(const Player* me, const SpyroMpPeer* others, int peers) {
    const unsigned slot = (unsigned)me->slot;
    uint32_t chef = s_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
    if (moby_type(chef) != 0xBB || !in_ram(ai) || !in_ram(ai + 0x94)) return;
    sunny_arena(me, others, peers);
    sunny_repeat();
    /* The player leading the round left the level. */
    if (beach.remote && s_frame >= beach.until && !(beach.present & (1u << (beach.remote - 1))) && (beach.arena & (1u << slot))) {
        if (!(beach.arena & ((1u << slot) - 1))) sunny_adopt();
        else if (s_frame < beach.until + 60) return;
        else sunny_adopt();
    }
    unsigned phase = psx_mod_read_word(ai + 0x94);
    unsigned active = psx_mod_read_byte(ai + 0x43) && (phase == 2 || phase == 6);
    unsigned bits = psx_mod_read_byte(W_LEVEL_ORBS + 6) & 7;
    if (bits) {
        const uint32_t flags[] = {0x80067148u, 0x80066FF0u};
        for (int i = 0; i < 2; ++i)
            psx_mod_write_byte(flags[i], psx_mod_read_byte(flags[i]) | bits);
        if (!active && !psx_mod_read_byte(chef + 0x48)) {
            unsigned next = bits & 4 ? 8 : bits & 2 ? 4 : 0;
            if (phase < next) {
                psx_mod_write_word(ai + 0x94, next);
                psx_mod_write_byte(ai + 0x42, psx_mod_read_byte(ai + 0x40));
                psx_mod_write_byte(ai + 2, next == 4 ? 4 : 3);
            }
        }
    }
    if (beach.remote) {
        /* A second invitation may have been accepted in flight. Do not
         * start a fresh round when the other player's wave ends. */
        if ((phase == 1 || phase == 5) && !psx_mod_read_byte(chef + 0x48))
            psx_mod_write_word(ai + 0x94, phase - 1);
        /* A lost connection takes a while to show. Hold the turtles still
         * until it does, so that the round can go on from here. */
        const int silent = s_frame >= beach.until && s_frame < beach.until + 150 &&
                           (beach.present & (1u << (beach.remote - 1))) && (beach.phase == 2 || beach.phase == 6);
        for (int j = 0; j < 13; ++j) {
            if (s_frame >= beach.until && !silent) { sunny_remove(j); continue; }
            uint32_t m = beach.mirrors[j], a = sunny_turtle_ai(m);
            if (!a) continue;
            if (silent) { psx_mod_write_byte(m + 0x48, 6); continue; }
            if (beach.hit[j]) {
                SunnyHit h = {'T', W_SUNNY, 1, beach.hit[j], beach.round, ++beach.sent,
                    beach.ids[j], rd16(a + 6), rd16(a + 8), rd16(a + 10)};
                spyro_mp_net_send_msg((uint8_t*)&h, sizeof h);
                beach.hit[j] = 0;
            }
            if (psx_mod_read_byte(m + 0x48) != 6) psx_mod_write_byte(m + 0x48, 0);
        }
        if (s_frame >= beach.until && !silent) beach.remote = 0;
        return;
    }
    if (active != beach.active) {
        if (active) {
            beach.round = s_frame;
            beach.seq = 0;
            memset(beach.last_hit, 0, sizeof beach.last_hit);
        }
        beach.active = active;
        if (test_mode_log()) {
            char line[128];
            snprintf(line, sizeof line, "sunny chef slot=%u round=%u phase=%u active=%u cursor=%u",
                slot, beach.round, phase, active, psx_mod_read_byte(ai + 0x42));
            test_log_line(line);
        }
    } else if (!active || !peers || (s_frame & 1)) return;
    SunnyWave wave;
    const unsigned size = sunny_wave(&wave, active ? 0 : 2);
    spyro_mp_net_send_msg((uint8_t*)&wave, (int)size);
}

static void apply(const uint8_t* msg, int len, int from, const Player* me, const Player* others, int n_others) {
    if (len == sizeof(GlacierRoom) && msg[0] == 'V' && msg[1] == W_GLACIER) {
        if (glacier_active()) glacier_receive(msg);
        return;
    }
    if (len == sizeof(SkelosRoom) && msg[0] == 'V' && msg[1] == W_SKELOS) {
        if (skelos_active()) skelos_receive(msg, from);
        return;
    }
    if (len == sizeof(ZephyrRoom) && msg[0] == 'V' && msg[1] == W_ZEPHYR) {
        if (zephyr_active()) zephyr_receive(msg);
        return;
    }
    if (len == sizeof(ScorchRoom) && msg[0] == 'V' && msg[1] == W_SCORCH) {
        if (scorch_active()) scorch_receive(msg, from);
        return;
    }
    if (len == sizeof(FractureRoom) && msg[0] == 'V' && msg[1] == W_FRACTURE) {
        if (fracture_active()) fracture_receive(msg, from);
        return;
    }
    if (msg[0] == 'V' && len >= 4 && msg[1] == W_GULP) {
        if (gulp_active()) gulp_receive(msg, len, from);
        return;
    }
    if (msg[0] == 'V' && len >= 4 && msg[1] == W_RIPTO) {
        if (ripto_active()) ripto_receive(msg, len, from);
        return;
    }
    if (len == sizeof(MagmaRoom) && msg[0] == 'V' && msg[1] == W_MAGMA) {
        if (magma_active()) magma_receive(msg, from);
        return;
    }
    if (len == sizeof(ShadyRoom) && msg[0] == 'V' && msg[1] == W_SHADY) {
        if (shady_active()) shady_receive(msg, from);
        return;
    }
    if (len == 4 && msg[0] == 'F' && msg[1] == W_CLOUD_TEMPLES && msg[3] == 'd') {
        if (cloud_active()) cloud_beast_receive(msg);
        return;
    }
    if (len == sizeof(CloudShot) && msg[0] == 'F' && msg[1] == W_CLOUD_TEMPLES) {
        if (cloud_active()) cloud_fire_receive(msg, from);
        return;
    }
    if (len == 4 && msg[0] == 'F' && msg[1] == s_level && msg[3] == 'd') {
        if (shots_active()) shots_down_receive(msg);
        return;
    }
    if (len == sizeof(ShotMsg) && msg[0] == 'F' && msg[1] == s_level && s_level != W_CLOUD_TEMPLES) {
        if (shots_active()) shots_receive(msg, from);
        return;
    }
    if (len == sizeof(CloudRoom) && msg[0] == 'V' && msg[1] == W_CLOUD_TEMPLES) {
        if (cloud_active()) cloud_receive(msg, from);
        return;
    }
    if (len == sizeof(MarshRoom) && msg[0] == 'V' && msg[1] == W_MARSH) {
        if (marsh_active()) marsh_receive(msg, from);
        return;
    }
    if (len == sizeof(RoboRoom) && msg[0] == 'V' && msg[1] == W_ROBOTICA) {
        if (robo_active()) robo_receive(msg, from);
        return;
    }
    if (len == sizeof(MetroRoom) && msg[0] == 'V' && msg[1] == W_METROPOLIS) {
        if (metro_active()) metro_receive(msg, from);
        return;
    }
    if (len == sizeof(BallDrop) && msg[0] == W_BALLS_MSG) { balls_receive(msg, from); return; }
    if (len == sizeof(JarRoom) && msg[0] == W_JARS_MSG) { jar_receive(msg); return; }
    if (len == sizeof(ZephyrSeeds) && msg[0] == 'V' && msg[1] == W_ZEPHYR) {
        if (zephyr_active()) zephyr_seeds_receive(msg);
        return;
    }
    if (len == sizeof(ShoresRoom) && msg[0] == 'V' && msg[1] == W_DRAGON_SHORES) {
        if (shores_active()) shores_receive(msg, from);
        return;
    }
    if (len == sizeof(BreezeRoom) && msg[0] == 'V' && msg[1] == W_BREEZE) {
        if (breeze_active()) breeze_receive(msg, from);
        return;
    }
    if (len == sizeof(CannonShot) && msg[0] == 'F' && cannon_level(msg[1])) {
        cannon_receive(msg, from);
        return;
    }
    if (len == sizeof(CrushShot) && msg[0] == 'F' && msg[1] == W_CRUSH) {
        if (me && s_level == W_CRUSH) crush_receive(msg);
        return;
    }
    if (len == sizeof(HRoom) && msg[0] == 'V' && msg[1] == W_HURRICOS) {
        if (s_level == W_HURRICOS && s_base) h_receive(msg, from);
        return;
    }
    if (len >= 2 && s_level == W_SUNNY && msg[1] == W_SUNNY &&
        (msg[0] == 'V' || (me && msg[0] == 'T'))) {
        sunny_receive(msg, len, from);
        return;
    }
    const int bubble = (len == W_BUBBLE_LEN && s_level == W_AQUARIA) || (len == W_FIREBALL_LEN && s_level == W_RIPTO);
    if ((len == 8 && msg[0] == 'X') || ((len == W_SHOT_LEN || bubble) && msg[0] == 'F')) {
        uint16_t level;
        uint32_t base;
        memcpy(&level, msg + 2, 2);
        memcpy(&base, msg + 4, 4);
        if (level != s_level || base != s_base) return;
        if (msg[0] == 'F') shot_receive(msg, bubble);
        else if (from >= 0 && from < SPYRO_MP_MAX_PLAYERS) {
            s_plate_from[from] = msg[1];
            s_plate_until[from] = s_frame + W_PLATE_EXPIRE;
        }
        return;
    }
    if (len == PORTAL_LEN && msg[0] == 'Q') {
        if (!memcmp(msg + 2, &s_level, 2) && !memcmp(msg + 4, &s_base, 4)) portal_receive(msg);
        return;
    }
    if (len == 12 && msg[0] == 'V') { statue_receive(msg); return; }
    if (len && msg[0] == 'K') { hockey_receive(msg, len, from, me, others, n_others); return; }
    if (me && len == IDOL_BYTES && msg[0] == 'I' && msg[1] == 'S') {
        idol_receive(msg, from, me->slot);
        return;
    }
    if (len == 5 && msg[0] == 't' && msg[1] == 'p' && me && msg[2] == s_level &&
        (msg[3] == me->slot || (msg[3] == 255 && msg[4] == from)) &&
        teleport_enabled() && find_player(from, me, others, n_others)) {
        /* Resolve only live slots. Never accept coordinates from a command. */
        const Player* dest = find_player(msg[4], me, others, n_others);
        if (dest) teleport_to(dest);
        return;
    }
    if (len >= 6 && msg[0] == W_GLIMMER_MSG) { glimmer_apply(msg, len, from, me, others, n_others); return; }
    if ((len == 9 || len == 10) && msg[0] == 'U' && s_level == W_HURRICOS) {
        uint32_t base;
        memcpy(&base, msg + 4, 4);
        if (base == s_base && msg[2] == W_HURRICOS && !msg[3]) {
            s_diodes |= msg[1] & 63;
            s_sockets |= msg[8] & 63;
            if (len == 10) s_fan_buttons |= msg[9] & 7;
        }
        return;
    }
    if (len == W_LEVEL_EVENT_BYTES && msg[0] == 'U') {
        uint16_t level;
        uint32_t base;
        memcpy(&level, msg + 2, 2);
        memcpy(&base, msg + 4, 4);
        if (level == s_level && base == s_base) {
            if (level == W_AQUARIA) s_water_finished |= msg[1] & W_AQUARIA_SWITCH_MASK;
            if (level == W_SUNNY) s_plate_latched |= msg[1] & s_plate_permanent;
            if (level == W_COLOSSUS) {
                s_yeti_finished |= msg[1] & 1u;
                if (msg[1] & 2) s_yeti_remote_until = s_frame + 90;
            }
        }
        return;
    }
    if (len == W_DROP_LEN && msg[0] == 'J') {
        uint16_t level;
        uint32_t base;
        memcpy(&level, msg + 2, 2);
        memcpy(&base, msg + 4, 4);
        if (level == s_level && base == s_base)
            for (unsigned i = 0; i < W_GEM_BYTES; ++i) s_drop_pending[i] |= msg[8 + i];
        return;
    }
    if (len == 12 && msg[0] == 'A') {
        uint16_t level, serial; uint32_t base;
        memcpy(&level, msg + 2, 2); memcpy(&base, msg + 4, 4); memcpy(&serial, msg + 10, 2);
        if (level != s_level || base != s_base || local_terrain_anim(msg[1]) || dyn_seen(from, serial)) return;
        run_anim(msg);
        return;
    }
    if (len == 12 && msg[0] == 'H') {
        uint16_t level, serial; uint32_t base;
        memcpy(&level, msg + 2, 2); memcpy(&base, msg + 4, 4); memcpy(&serial, msg + 10, 2);
        if (level != s_level || base != s_base || dyn_seen(from, serial)) return;
        const int key = msg[8] != 0xFF ? msg[8] : -1;
        if (count_gem(msg[1], key, 1)) ++s_dyn_recv;
        if (msg[1] < 5 && key >= 0 && s_gem_colour[key] != W_NO_COLOUR)
            remove_gem_source(key);
        return;
    }
    if (len == 13 && msg[0] == 'T' && test_mode()) {
        for (int k = 0; k < 3; ++k) {
            uint32_t w; memcpy(&w, msg + 1 + 4 * k, 4);
            psx_mod_write_word(W_SPYRO_ADDR + 4u * (uint32_t)k, w);
        }
        return;
    }
    if (len >= 10 && msg[0] == 'L') {
        uint16_t level, count; uint32_t base;
        memcpy(&level, msg + 2, 2); memcpy(&base, msg + 4, 4); memcpy(&count, msg + 8, 2);
        const int bytes = (count + 7) / 8;
        if (level != s_level || base != s_base || count != s_count || len < 10 + 2 * bytes) return;
        ++s_sum_recv;
        const uint8_t* gems = msg + 10;
        const uint8_t* desp = gems + bytes;
        for (int i = 0; i < s_count; ++i) {
            const uint32_t m = s_base + (uint32_t)i * W_MOBY;
            if (((gems[i >> 3] >> (i & 7)) & 1) && !s_gem_done[i] && moby_type(m) == 1 && !gem_picked(m))
                s_sum_gems += (unsigned)pick_gem(i);
            if (((desp[i >> 3] >> (i & 7)) & 1) && moby_type(m) != 1 && !gem_container((unsigned)i))
                despawn_local(i);
        }
        return;
    }
    if (len == W_PROGRESS_LEN && msg[0] == 'P') {
        merge_progress(msg);
        speedway_merge_victories(msg[1]);
        return;
    }
    if (len == W_BITS_LEN && msg[0] == 'B') { merge_bits(msg); return; }
    if (len >= 8 && msg[0] == 'h') { hit_receive(msg, len, from); return; }
    if (len >= 8 && msg[0] == 'D') {
        uint16_t level; uint32_t base;
        memcpy(&level, msg + 2, 2); memcpy(&base, msg + 4, 4);
        if (level != s_level || base != s_base || len < 8 + 2 * msg[1]) return;
        for (int k = 0; k < msg[1]; ++k) {
            uint16_t idx; memcpy(&idx, msg + 8 + 2 * k, 2);
            if (idx < s_setup && !gem_container(idx) && moby_type(s_base + (uint32_t)idx * W_MOBY) != 1)
                despawn_local(idx);
        }
        return;
    }
    if (len == 10 && msg[0] == 'G') {
        uint16_t level, idx; uint32_t base;
        memcpy(&level, msg + 2, 2); memcpy(&base, msg + 4, 4); memcpy(&idx, msg + 8, 2);
        if (level != s_level || base != s_base || idx >= s_count || s_gem_done[idx]) return;
        const uint32_t m = s_base + (uint32_t)idx * W_MOBY;
        if (moby_type(m) != 1 || gem_picked(m)) return;
        s_gems_recv += (unsigned)pick_gem(idx);
        return;
    }
    if (len < 8 || msg[0] != 'W') return;
    uint16_t level; uint32_t base;
    memcpy(&level, msg + 2, 2);
    memcpy(&base, msg + 4, 4);
    if (level != s_level || base != s_base) return;   /* another level */
    int at = 8;
    for (int k = 0; k < msg[1]; ++k) {
        uint16_t idx, ai;
        if (at + 4 > len) return;
        memcpy(&idx, msg + at, 2);
        memcpy(&ai, msg + at + 2, 2);
        at += 4;
        const int gone = (ai & 0x8000) != 0;
        ai &= 0x7FFF;
        s_gone_recv += gone;
        const int body = W_MOBY + ai;
        if (at + body > len) return;
        const uint8_t* src = msg + at;
        at += body;
        if (idx >= s_setup || !tracked(idx)) continue;
        const uint32_t m = s_base + (uint32_t)idx * W_MOBY;
        const uint32_t type = moby_type(m);
        if (local_script_actor(idx, type) || cloud_held(idx) || marsh_held(idx) || robo_held(idx) || metro_held(idx)) continue;
        if (level == W_AQUARIA && type == W_AQUARIA_SEAHORSE) continue;
        const int lizard = level == W_SKELOS && type == 0x49;
        const int mine = breeze_mine(idx) >= 0;
        if (mine && (src[0x48] == 0x63 || psx_mod_read_byte(m + 0x48) == 0x63)) continue;
        /* The scene belongs to its player, here or there. */
        if (skelos_stale(idx) || (lizard && (skelos_eating(src[0x48]) || skelos_eating(psx_mod_read_byte(m + 0x48))))) continue;
        /* State 5 is a hit that ends in death: the closest player may not know yet. */
        if (lizard && psx_mod_read_byte(m + 0x48) == 5 && src[0x48] != 5) continue;
        if (level == 12 && type == W_IDOL_FISH && (gone || ai != W_FISH_AI)) continue;
        if (gone_byte(m) || src[0x48] >= 0xFDu) continue;   /* 'D' does those */
        if (shots_stale(idx, type, src)) continue;
        if ((uint32_t)(src[0x36] | src[0x37] << 8) != type) continue;   /* not the same object */
        const uint32_t p = psx_mod_read_word(m);
        if (idx >= s_count && (gone || ai || !in_ram(p))) continue;   /* spawned at setup: moby bytes only, never +0 */
        /* Back from gone: the sender's AI block is at the same address. */
        const uint32_t sp = gone ? 0 : (uint32_t)(src[0] | src[1] << 8 | src[2] << 16 | (uint32_t)src[3] << 24);
        if (!gone && (!in_ram(sp) || ai != s_ai_len[idx])) continue;
        /* Its data only where OUR moby has it (or had it at level setup,
         * when it is gone here): an AI block written anywhere else lands on
         * someone else's data. */
        if (!gone && ai && sp != p && (in_ram(p) || sp != s_ai_ptr[idx])) continue;
        /* The sender thought it was the closest; if we see ourselves closer,
         * we keep ours (and send it). */
        const int boss = level == W_CRUSH && idx == 0 && type == 143;
        if (boss) {
            if (gone || ai != 0x48 || !in_ram(p)) continue;
            /* A reload starts with seven HP and an idle introduction. Even
             * when closer, that player must adopt the surviving fight. */
            const uint8_t* remote = src + W_MOBY;
            int hp = psx_mod_read_byte(p + 0x28), incoming = remote[0x28];
            int active = psx_mod_read_byte(p + 0x2E), started = remote[0x2E];
            if (incoming > 7 || (!incoming && src[0x48] != 20)) continue;
            if (hp && incoming > hp) continue;
            if (!hp && psx_mod_read_byte(m + 0x48) == 20) continue;
            if (hp == incoming && (active > started || (active == started &&
                we_own(me, others, n_others, rd(m + 12), rd(m + 16), rd(m + 20))))) continue;
            if (!remote[0x40] && psx_mod_read_word(p + 0x48)) crush_clear_shield(p);
        } else if (level == 12 && type == W_IDOL_FISH) {
            if (!idol_accept_fish(idx, m, src[0x48], from, me->slot)) continue;
        } else {
            const int holder = hit_holder(idx, me, others, n_others);
            if (holder >= 0 && holder != me->slot && holder != from) continue; /* sent before the hit */
            int keep = we_own_moby(m, me, others, n_others);
            if (zephyr_falling(idx)) continue;
            if (level == W_ZEPHYR && type == 0xD0 && src[0x48]) keep = 0;
            keep = plant_keep(idx, type, src, keep, from, me->slot);
            keep = shark_keep(idx, type, src[0x48], keep, from, me->slot);
            if (level == W_GLACIER) keep = glacier_keep(idx, type, m, p, src, ai, keep);
            if (lizard && ai > 0x3C && !skelos_started(m) && memcmp(src + W_MOBY + 0x3C, "\0\0\0", 4)) keep = 0;
            /* Ours fell through the floor: near us only by its wrong position, and
             * too far to be sent. The other player's is the good one. */
            if (keep && level == W_CLOUD_TEMPLES && type == 0x1EEu &&
                dist2(me, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14)) > (int64_t)W_SYNC_DIST * W_SYNC_DIST) keep = 0;
            if (keep) { ++s_kept_n[idx]; continue; }
        }
        /* A switch from idle delivered by the network is not a local hit,
         * even if we are supercharging beside the player who hit it. */
        if (level == 12 && !psx_mod_read_byte(m + 0x48) && src[0x48])
            s_remote_break[idx] = 1;
        ++s_applied_n[idx];
        s_applied_at[idx] = s_frame ? s_frame : 1;
        {   /* how far the update moves it (smoothing stats) */
            int32_t nx, ny, nz; memcpy(&nx, src + 0x0C, 4); memcpy(&ny, src + 0x10, 4); memcpy(&nz, src + 0x14, 4);
            const int64_t dx = nx - rd(m + 0x0C), dy = ny - rd(m + 0x10), dz = nz - rd(m + 0x14);
            const int64_t d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > 0) { ++s_snap_n; s_snap_sum += (uint64_t)d2; if (d2 > s_snap_max) s_snap_max = d2; if (d2 > 200 * 200) ++s_snap_big; }
        }
        s_gone_applied += gone;
        /* Its victim's copy is on top of them (sub-state 2). Ours skips to what it
         * does next, walking away, with the same timer the game gives it. */
        const int squashing = !gone && level == W_MARSH && type == W_MARSH_BRUTE && src[0x49] == 2;
        /* Never the bucket link: +0x04 (next moby in the bucket list) and the
         * word at +0x34 (bucket index; +0x36 is the type, the same on both).
         * They describe OUR lists; the sender's values leave the moby in a
         * list its index does not name, and the game's next relink
         * (0x80041538) or Despawn walks that list forever without finding it.
         * relink_bucket, below, then moves it to the bucket of its position:
         * the game only does that for actors its own update moves. */
        for (uint32_t off = (gone || !in_ram(p)) ? 0 : 4; off < W_MOBY; off += 4) {
            if (off == 0x04 || off == 0x34) continue;
            if (boss && off == 0x18) continue; /* local flame contact */
            if (level == W_GLACIER && (type == 0x50 || type == 0x5A || type == 0x61) && off == 0x18) continue;
            uint32_t w; memcpy(&w, src + off, 4);
            if (level == W_GLACIER && off == 0x48 && (type == 0x50 || type == 0x61))
                w = (w & ~0xFF0000u) | (psx_mod_read_word(m + off) & 0xFF0000u);
            if (level == W_GLACIER && type == 0x61 && off == 0x48 && src[0x48] == 1)
                w &= ~0xFF00u; /* the remote flame must not lock this player */
            if (((level == 12 && type == W_IDOL_FISH) || lizard) && off == 0x18)
                w &= ~0x10000u;
            if (mine && off == 0x18) continue; /* only its attacker's hit counts */
            /* A hit of ours that its update has not read yet, and not one the sender will read. */
            if (off == 0x18 && plant_is(idx, type)) w = (w & ~0x70000u) | (psx_mod_read_word(m + off) & 0x70000u);
            if (off == 0x18 && shark_is(idx, type)) w |= psx_mod_read_word(m + off); /* our shot, not read yet */
            if (off == 0x48) w = (w & ~0xFFu) | shark_state(idx, type, plant_state(idx, type, (uint8_t)w));
            /* State 1 would fire a second, real cannonball from here. */
            if (type == W_CANNON && cannon_level(level) && off == 0x48 && src[0x48] == 1) w = (w & ~0xFFu) | 2;
            /* Both hold the local Spyro down from any distance while these last. */
            if (level == W_COLOSSUS && type == W_BULL && off == 0x08 && !w) continue;
            if (squashing && off == 0x48) w = (w & ~0xFF00u) | 0x300u;
            psx_mod_write_word(m + off, w);
        }
        if (!gone)
            for (int off = 0; off < ai; off += 4) {
                uint32_t w; memcpy(&w, src + W_MOBY + off, 4);
                if (boss && (off == 0x24 || off == 0x40)) continue;
                if (squashing && !off) w = 0x78;
                if (shark_turn(idx, type, sp + (uint32_t)off)) continue;
                /* +0x34: time left hurting the local Spyro after a hit. +0x44: how long
                 * they have been in mode 4. The other half of each word is Crush's. */
                if (boss && (off == 0x34 || off == 0x44))
                    w = (w & 0xFFFF0000u) | (psx_mod_read_word(sp + (uint32_t)off) & 0xFFFFu);
                if (lizard && off == 0x1C) { /* our own mound, until it comes out */
                    if (!w) skelos_drop_mound(p);
                    continue;
                }
                if (level == W_GLACIER && type == 0x50 && off >= 0x2C) continue;
                if (level == W_GLACIER && type == 0x61 && off == 0x80) continue; /* local ice */
                if (level == W_GLACIER && type == 0x61) {
                    if ((idx == 6 || idx == 25) && off == 0x8C) continue; /* local rescue phase */
                    if (off == 0x44 && src[0x48] == 1)
                        w |= 0x10000u; /* native automatic check already belongs to the sender */
                }
                if (level == W_GLACIER && idx == 34 && (off < 0x10 || off == 0x18 || off >= 0x28)) continue;
                if (level == 12 && type == W_IDOL_FISH) {
                    /* Keep local path pointers, controller index and sound handle. */
                    if (off == 4 || off == 0x10 || off == 0x28) continue;
                    if (off == 0x2C) w = (w & 0xFFFFu) | (psx_mod_read_word(sp + off) & 0xFFFF0000u);
                }
                psx_mod_write_word(sp + (uint32_t)off, w);
            }
        s_sent_hash[idx] = hash_object(m, gone ? 0 : ai);   /* not ours to resend as changed */
        if (src[0x18] | src[0x19] | src[0x1A] | src[0x1B]) s_hit[idx].until = 0;   /* see send_owned */
        if (!gone) relink_bucket(m);
        if (level == W_CLOUD_TEMPLES) cloud_fire_saw(idx, type, src);
        else shots_saw(idx, type, src);
        ++s_stat_applied;
    }
}

static void debug_log(void);
static volatile int s_test_gem;

/* Whether this level already shows a partner's carried object: the hockey
 * puck, Gulp's bombs, the seeds and the marsh items have their own copies. */
int spyro_mp_world_shares_items(uint32_t level) {
    return level == W_COLOSSUS || level == W_GULP || level == W_ZEPHYR || level == W_MARSH;
}

void spyro_mp_world_reset(void) {
    memset(&storm, 0, sizeof storm);
    s_diodes = s_sockets = s_fan_buttons = 0;
    if (s_base && s_level == W_SUNNY && psx_mod_read_word(W_LEVEL_ADDR) == W_SUNNY)
        sunny_release_camera();
    s_base = 0;
    s_manual_talk = 0;
    s_test_gem = 0;
    memset(&breeze, 0, sizeof breeze);
    shores_release();
    memset(&shores, 0, sizeof shores);
    memset(&zephyr, 0, sizeof zephyr);
    memset(&scorch, 0, sizeof scorch);
    memset(&fracture, 0, sizeof fracture);
    memset(&magma, 0, sizeof magma);
    memset(&gulp, 0, sizeof gulp);
    memset(&ripto, 0, sizeof ripto);
    memset(&jars, 0, sizeof jars);
    s_plate_latched = 0;
    s_water_finished = 0;
    s_yeti_finished = s_yeti_playing = s_yeti_remote_until = 0;
    memset(&s_statues, 0, sizeof s_statues);
    memset(s_pay_live, 0, sizeof s_pay_live);
    memset(s_dyn, 0, sizeof s_dyn);
    memset(s_dyn_seen_n, 0, sizeof s_dyn_seen_n);
    memset(s_dyn_seen_at, 0, sizeof s_dyn_seen_at);
    memset(&s_glimmer, 0, sizeof s_glimmer);
}

/* Merge identities, never a peer's pose or timer. A local phase 2 reserves
 * its socket until native code debits the HUD and advances to phase 3.
 * Matching by socket lets peers pick interchangeable diodes in either order. */
static void hurricos_tick(void) {
    /* 800732E4 handles an already pressed switch without starting the
     * local hit timer at 800732D4. Preserve unrelated level flags. */
    const uint32_t switches = psx_mod_read_word(W_HURRICOS_SWITCHES);
    const unsigned prior_buttons = s_fan_buttons;
    for (unsigned j = 0; j < 3; ++j) {
        unsigned id = 170 + j, bit = 1u << j;
        if (id >= (unsigned)s_count || moby_type(h_moby(id)) != 123 ||
            !in_ram(h_ai(id)) || !in_ram(h_ai(id) + 0x13) || psx_mod_read_word(h_ai(id)) != j)
            continue;
        unsigned fan = psx_mod_read_word(h_ai(id) + 0x0C);
        if (fan >= (unsigned)s_count || moby_type(h_moby(fan)) != 77) continue;
        uint32_t button = h_moby(id);
        unsigned phase = h_state(id), camera = psx_mod_read_byte(button + 0x49);
        /* The native hit sets the bit before the camera reaches the fan.
         * Publish when slowing starts, or immediately for a saved switch. */
        if ((switches & bit) && !(phase == 1 && camera && !h_state(fan)))
            s_fan_buttons |= bit;
        if (!(s_fan_buttons & bit) || camera) continue;
        /* The short button update radius can leave a distant fan at full
         * speed even after a checkpoint. Run the saved-switch path once. */
        if (phase < 2) psx_mod_write_byte(button + 0x4A, 0xFF);
        else if (phase == 2 && psx_mod_read_byte(button + 0x4A) == 0xFF)
            psx_mod_write_byte(button + 0x4A, 8);
    }
    if (s_fan_buttons != (switches & 7))
        psx_mod_write_word(W_HURRICOS_SWITCHES, switches | s_fan_buttons);
    if (prior_buttons != s_fan_buttons) send_level_events();
    uint32_t ai[6], phase[6];
    unsigned reserved = 0, carried = 0;
    const unsigned before = s_diodes | (s_sockets << 8);
    for (unsigned i = 0; i < 6; ++i) {
        const uint32_t m = s_base + diode_ids[i] * W_MOBY;
        if (diode_ids[i] >= (unsigned)s_count || moby_type(m) != W_DIODE_TYPE) return;
        ai[i] = psx_mod_read_word(m);
        if (!in_ram(ai[i]) || !in_ram(ai[i] + 0x5B)) return;
        phase[i] = psx_mod_read_word(ai[i] + W_DIODE_PHASE);
        if (phase[i] > 4) return;
    }
    /* Receiving a robot's consumed link or death skips 80076B40/8007674C.
     * Release only the spawn delay. The fence owns its four local beams,
     * and diode placement still owns the shutdown and collision tracks. */
    static const unsigned robots[] = {134, 153}, fences[] = {225, 276};
    for (unsigned i = 0; i < 2; ++i) {
        if (fences[i] >= (unsigned)s_count) continue;
        uint32_t robot = h_moby(robots[i]), fence = h_moby(fences[i]);
        if (moby_type(robot) != 44 || moby_type(fence) != 91 || h_state(fences[i])) continue;
        uint32_t ai_robot = h_ai(robots[i]), ai_fence = h_ai(fences[i]);
        if (!in_ram(ai_robot) || !in_ram(ai_robot + 0x2B) ||
            !in_ram(ai_fence) || !in_ram(ai_fence + 0x1B) ||
            psx_mod_read_word(ai_fence + 0x18) != 1) continue;
        unsigned state = h_state(robots[i]);
        if (state != W_DESPAWNED && state != 5 && psx_mod_read_word(ai_robot + 0x28) != UINT32_MAX)
            continue;
        psx_mod_write_word(ai_fence + 0x18, 0);
        if (test_mode_log()) {
            char line[96];
            snprintf(line, sizeof line, "Hurricos fence=%u released by robot=%u state=%u",
                     fences[i], robots[i], state);
            test_log_line(line);
        }
    }
    for (unsigned i = 0; i < 6; ++i) {
        if (phase[i]) s_diodes |= 1u << i;
        if (phase[i] < W_DIODE_PLACING) continue;
        const unsigned slot = psx_mod_read_word(ai[i] + 8);
        if (slot > 1) continue;
        const unsigned gate = psx_mod_read_word(ai[i] + 12 + 4 * slot);
        if (gate >= 6) continue;
        reserved |= 1u << gate;
        if (phase[i] > W_DIODE_PLACING) s_sockets |= 1u << gate;
        else ++carried;
        /* Checkpoint setup can reset collision after the diode has settled. */
        if (phase[i] == 4 && s_frame % 30 == 0 && psx_mod_read_word(W_LEVEL_TICK) >= W_ANIM_QUIET)
            resume_door_tracks(gate, 1);
    }
    for (unsigned i = 0; i < 6; ++i) {
        if (!(s_diodes & (1u << i)) || phase[i] >= W_DIODE_PLACING) continue;
        const uint32_t m = s_base + diode_ids[i] * W_MOBY, p = ai[i];
        if (!phase[i]) {
            /* Silent equivalent of 8007BE3C. Leave the local save queues alone. */
            psx_mod_write_byte(m + 0x48, 1);
            psx_mod_write_byte(m + 0x49, 1);
            psx_mod_write_byte(m + 0x4A, 0xFF);
            psx_mod_write_byte(m + 0x4C, 0);
            psx_mod_write_byte(m + 0x4D, 0);
            psx_mod_write_byte(m + 0x4F, 0x30);
            psx_mod_write_word(m + 0x1C, 0);
            psx_mod_write_word(p + W_DIODE_PHASE, 1);
        }
        ++carried;
        for (unsigned slot = 0; slot < 2; ++slot) {
            const unsigned gate = psx_mod_read_word(p + 12 + 4 * slot);
            const unsigned socket = psx_mod_read_word(p + 0x48 + 4 * slot);
            if (socket >= (unsigned)s_count || gate >= 6 ||
                !(s_sockets & ~reserved & (1u << gate))) continue;
            reserved |= 1u << gate;
            --carried;
            psx_mod_write_byte(s_base + socket * W_MOBY + 0x49, 1);
            psx_mod_write_byte(m + 0x44, 0);
            psx_mod_write_byte(m + 0x4C, 0x18);
            psx_mod_write_byte(m + 0x4D, 1);
            psx_mod_write_word(p + 8, slot);
            psx_mod_write_word(p + W_DIODE_PHASE, 3);
            break;
        }
    }
    const unsigned prior = psx_mod_read_word(W_DIODE_COUNT);
    if (prior != carried) psx_mod_write_word(W_DIODE_COUNT, carried);
    if (before != (unsigned)(s_diodes | (s_sockets << 8))) send_level_events();
    if (test_mode_log() && (prior != carried || s_frame % 60 == 0)) {
        char line[160];
        snprintf(line, sizeof line, "hurricos picked=%02x sockets=%02x reserved=%02x hud=%u/%u phases=%u%u%u%u%u%u",
                 s_diodes, s_sockets, reserved, prior, carried,
                 phase[0], phase[1], phase[2], phase[3], phase[4], phase[5]);
        test_log_line(line);
    }
}

#include "spyro_mp_speedway.h"

static void world_vblank(CPUState* cpu) {
    static uint8_t buf[SPYRO_MP_MSG_MAX];
    ++s_frame;
    s_manual_talk = 0;
    s_cpu = cpu;
    if (s_test_gem) {
        const int g = s_test_gem - 1;
        s_test_gem = 0;
        if (g < s_count && moby_type(s_base + (uint32_t)g * W_MOBY) == 1 && !gem_picked(s_base + (uint32_t)g * W_MOBY)) pick_gem(g);
    }
    debug_log();
    const int my_slot = spyro_mp_net_my_slot();
    const uint32_t state = psx_mod_read_word(W_STATE_ADDR);
    if (my_slot < 0 || (spyro_mp_speed != 1 && !(spyro_mp_room_cheats() & MP_SPEED)))
        spyro_mp_speed = 1;
    if (my_slot < 0 || !(spyro_mp_room_cheats() & MP_FLIGHT)) spyro_mp_free_flight = 0;
    {   /* The camera's place means nothing in another level. */
        static uint32_t cam_level;
        const uint32_t now_level = psx_mod_read_word(W_LEVEL_ADDR);
        if (my_slot < 0 || !(spyro_mp_room_cheats() & MP_FREECAM) || now_level != cam_level) spyro_mp_freecam_set(0);
        cam_level = now_level;
    }
    unlock_abilities(my_slot >= 0 ? spyro_mp_room_cheats() & MP_ABILITIES : spyro_mp_solo_abilities());
    const uint16_t level = (uint16_t)psx_mod_read_word(W_LEVEL_ADDR);
    const uint32_t base = psx_mod_read_word(W_MOBYS_PTR);
    /* A death can reload Aquaria at the same addresses. The progress lives
     * for the whole visit, while the applied projection belongs to one load. */
    if (my_slot < 0 || (level && level != W_AQUARIA)) s_water_finished = 0;
    if (my_slot < 0 || (level && level != W_SUNNY)) s_plate_latched = 0;
    if (level == W_SUNNY && state == 3) s_plate_tick = 0;
    if (my_slot < 0 || (level && level != W_COLOSSUS)) {
        s_yeti_finished = s_yeti_playing = s_yeti_remote_until = 0;
        memset(&s_statues, 0, sizeof s_statues);
    }
    int from, len;
    const int demo = psx_mod_read_word(W_DEMO_ADDR) != 0;
    if (my_slot < 0 || demo || (level && level != W_GLACIER)) {
        uint8_t catapult = my_slot < 0 || demo ? 0 : ice.room.catapult;
        memset(&ice, 0, sizeof ice);
        ice.room.catapult = catapult;
    }
    if (level == W_GLACIER && state == 3) ice.reload = 1;
    if (my_slot < 0 || demo || (level && level != W_SKELOS)) memset(&skelos, 0, sizeof skelos);
    if (level == W_SKELOS && state == 3) skelos.reload = 1;
    if (my_slot < 0 || demo || (level && level != W_BREEZE)) memset(&breeze, 0, sizeof breeze);
    if (my_slot < 0 || demo || (level && level != W_DRAGON_SHORES)) { shores_release(); memset(&shores, 0, sizeof shores); }
    if (my_slot < 0 || demo || (level && level != W_ZEPHYR)) memset(&zephyr, 0, sizeof zephyr);
    if (my_slot < 0 || demo || (level && level != W_SCORCH)) memset(&scorch, 0, sizeof scorch);
    if (my_slot < 0 || demo || (level && level != W_FRACTURE)) memset(&fracture, 0, sizeof fracture);
    if (my_slot < 0 || demo || (level && level != W_MAGMA)) magma_leave();
    if (my_slot < 0 || demo || (level && level != W_SHADY)) shady_leave();
    if (my_slot < 0 || demo || (level && level != W_CLOUD_TEMPLES)) cloud_leave();
    if (my_slot < 0 || demo || (level && level != W_MARSH)) marsh_leave();
    if (my_slot < 0 || demo || (level && level != W_ROBOTICA)) robo_leave();
    if (my_slot < 0 || demo || (level && level != W_METROPOLIS)) metro_leave();
    if (my_slot < 0 || demo || (level && level != jars.room.level)) {
        memset(&jars, 0, sizeof jars);
        jars.room.level = (uint8_t)level;
    }
    if (state == 3) jars.base = 0;
    if (my_slot < 0 || demo || (level && level != balls.level)) balls_clear();
    if (state == 3) balls.base = 0;
    if (level == W_ZEPHYR && state == 3) zephyr_reload();
    if (level == W_SCORCH && state == 3) scorch_reload();
    if (level == W_FRACTURE && state == 3) {
        fracture_yield();
        fracture_reload();
    }
    if (level == W_MAGMA && state == 3) magma_reload();
    gulp_always(level, demo ? -1 : my_slot);
    if (level == W_GULP && state == 3) gulp_reload();
    ripto_always(level, demo ? -1 : my_slot);
    if (level == W_RIPTO && state == 3) ripto_reload();
    if (level == W_SHADY && state == 3) shady_reload();
    if (level == W_CLOUD_TEMPLES && state == 3) cloud_reload();
    if (my_slot < 0 || demo || state == 3 || level != s_level || base != s_base) shots_clear();
    if (level == W_MARSH && state == 3) marsh_reload();
    if (level == W_ROBOTICA && state == 3) robo_reload();
    if (level == W_METROPOLIS && state == 3) metro_reload();
    if (level == W_COLOSSUS && state == 3) hockey_reload();
    if (!speedway_level(level) || level != s_level || my_slot < 0 || demo || state == 3 || base != s_base) {
        course.attempt = 0;
        speedway_wait(0);
    }
    if (my_slot < 0 || demo || level != W_HURRICOS) s_diodes = s_sockets = s_fan_buttons = 0;
    if (my_slot < 0 || demo || (level && level != W_HURRICOS)) memset(&storm, 0, sizeof storm);
    if (level == W_HURRICOS && state == 3) storm.reload = 1;
    if (my_slot < 0 || demo || state != 0 || !level || !in_ram(base)) {
        /* Paused or talking in the same level: gems picked up meanwhile by
         * the others still count (only the counters are written). */
        const int same = my_slot >= 0 && !demo && level && s_base && base == s_base && level == s_level;
        /* A challenge win goes straight from the reload to the dialogue and
         * the results menu. Share the orb without waiting for gameplay. */
        if (my_slot >= 0 && !demo && speedway_level(level) && (state == 1 || state == 2) &&
            !course.attempt && s_frame % 15 == 0 &&
            (psx_mod_read_byte(W_LEVEL_ORBS + psx_mod_read_word(W_LEVEL_INDEX)) & 1)) send_progress();
        /* A racer at a pause or conversation is still in the attempt.
         * Keep the last snapshot alive without running any actors here. */
        if (same && (state == 4 || state == 1) && speedway_level(level) && course.attempt &&
            !course.out && !psx_mod_read_byte(0x8006ABF8u) && s_frame % 15 == 0)
            spyro_mp_net_send_msg(&course, sizeof course);
        if (same && state == 2 && speedway_level(level) && course.attempt &&
            course.hits != UINT32_MAX && !psx_mod_read_byte(0x8006ABF8u)) {
            speedway_tick(my_slot, 1, 1);
            return;
        }
        if (same && state == 2 && speedway_won()) {
            /* Repeat the final echo for existing racers without accepting
             * new attempts while the native menu waits for confirmation. */
            if (s_frame % 15 == 0) {
                spyro_mp_net_send_msg(&course, sizeof course);
                send_progress();
            }
        } else if (state == 2) course.attempt = 0;
        speedway_wait(0);
        if (s_base && s_level == W_SUNNY && level == s_level && base == s_base &&
            (!same || s_frame >= beach.until)) sunny_release_camera();
        if (same && s_level == W_SUNNY && state == 3) {
            sunny_yield(1);
            sunny_repeat();
        }
        if (!same) { s_base = 0; hockey_reset(); }
        while ((len = spyro_mp_net_recv_msg(buf, sizeof(buf), &from)) > 0)
            if (same && !speedway_level(level) && (buf[0] == 'G' || buf[0] == 'H' || buf[0] == 'A' || buf[0] == 'J' || buf[0] == 'U' || buf[0] == 'V' || buf[0] == W_GLIMMER_MSG))
                apply(buf, len, from, 0, 0, 0);
        if (same && !speedway_level(level)) {
            send_dyn_gems();
            glimmer_send_finished();
            if (level == W_GLACIER && state == 1 && glacier_active()) {
                glacier_rescues();
                if (ice.dirty || s_frame % 30 == 0) glacier_send();
            } else if (level == W_GLACIER && (ice.room.catapult || ice.room.rescues) &&
                       s_frame % 30 == 0) glacier_send();
            if (level == W_SKELOS && (state == 1 || state == 4) && skelos.room.tag && s_frame % 30 == 0) skelos_send();
            if (level == W_BREEZE && breeze.room.tag && s_frame % 20 == 0) breeze_send();
            if (jar_level(level) && jars.count && s_frame % 20 == 5) jar_send();
            if (level == W_ZEPHYR && zephyr.room.tag && s_frame % 20 == 0) { zephyr_send(); zephyr_seeds_send(); }
            if (level == W_SCORCH && (state == 1 || state == 4)) scorch_idle_send();
            if (level == W_FRACTURE && (state == 1 || state == 4)) fracture_idle_send();
            if (level == W_MAGMA && (state == 1 || state == 4)) magma_idle_send();
            if (level == W_SHADY && (state == 1 || state == 4)) shady_idle_send();
            if (level == W_CLOUD_TEMPLES && (state == 1 || state == 4)) cloud_idle_send();
            if (level == W_MARSH && (state == 1 || state == 4)) marsh_idle_send();
            if (level == W_ROBOTICA && (state == 1 || state == 4)) robo_idle_send();
            if (level == W_METROPOLIS && (state == 1 || state == 4)) metro_idle_send();
            /* The coach can offer the next match before dialogue ends. */
            if (state == 1 && s_frame % 15 == 0 &&
                ((level == W_GLACIER && psx_mod_read_byte(W_LEVEL_ORBS + 11)) ||
                 (level == W_SKELOS && (psx_mod_read_byte(W_LEVEL_ORBS + 10) || psx_mod_read_byte(W_TALISMANS + 10))) ||
                 (level == W_BREEZE && psx_mod_read_byte(W_BREEZE_ORBS)) ||
                 level == W_DRAGON_SHORES || /* tokens: the dialogue and the films can last */
                 (level == W_ZEPHYR && (psx_mod_read_byte(W_ZEPHYR_ORBS) || psx_mod_read_byte(W_TALISMANS + 13))) ||
                 (level == W_SCORCH && psx_mod_read_byte(W_SCORCH_ORBS)) ||
                 (level == W_FRACTURE && psx_mod_read_byte(W_FRACTURE_ORBS)) ||
                 (level == W_MAGMA && (psx_mod_read_byte(W_MAGMA_ORBS) || psx_mod_read_byte(W_MAGMA_TALISMAN))) ||
                 (level == W_SHADY && (psx_mod_read_byte(W_SHADY_ORBS) || psx_mod_read_byte(W_TALISMANS + 16))) ||
                 (level == W_CLOUD_TEMPLES && (psx_mod_read_byte(W_CLOUD_ORBS) || psx_mod_read_byte(W_TALISMANS + 23))) ||
                 (level == W_MARSH && (psx_mod_read_byte(W_MARSH_ORBS) || psx_mod_read_byte(W_TALISMANS + 22))) ||
                 (level == W_ROBOTICA && psx_mod_read_byte(W_ROBO_ORBS)) ||
                 (level == W_METROPOLIS && psx_mod_read_byte(W_METRO_ORBS)) ||
                 (level == W_HURRICOS && h_awarded()) ||
                 (level == W_AQUARIA && (psx_mod_read_byte(W_LEVEL_ORBS + 5) & 7)) ||
                 (level == W_COLOSSUS && (psx_mod_read_byte(W_LEVEL_ORBS + 3) & 7)) ||
                 (level == W_SUNNY && (psx_mod_read_byte(W_LEVEL_ORBS + 6) & 7))))
                send_progress();
            if ((state == 1 || state == 4) && s_frame % W_SUMMARY == 0) send_level_events();
            if (level == W_HURRICOS && storm.finish && state == 1 && s_frame % 15 == 0) h_send();
        }
        return;
    }
    if (base != s_base || level != s_level) scan(base, level);
    if (level == 12) idol_contacts();

    Player me = { rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8), my_slot };
    static SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    Player others[SPYRO_MP_MAX_PLAYERS];
    int n_others = 0;
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    for (int i = 0; i < n; ++i) {
        if (peers[i].cur.level != level || peers[i].cur.game_state != 0) continue;
        Player* o = &others[n_others++];
        memcpy(&o->x, peers[i].cur.block + 0, 4);
        memcpy(&o->y, peers[i].cur.block + 4, 4);
        memcpy(&o->z, peers[i].cur.block + 8, 4);
        o->slot = peers[i].slot;
    }

    crush_replica = level == W_CRUSH && !we_own(&me, others, n_others,
        rd(base + 12), rd(base + 16), rd(base + 20));
    if (level == 12) {
        unsigned leader = (unsigned)my_slot;
        for (int i = 0; i < n; ++i)
            if (peers[i].cur.level == level && peers[i].slot < leader) leader = peers[i].slot;
        if (leader != s_puzzle.leader) s_puzzle.last_sync = 0;
        s_puzzle.leader = leader;
        s_puzzle.school = idol_school(&me, others, n_others);
    }
    char line[SPYRO_MP_CHAT_CAP];
    if (level == W_SUNNY) {
        sunny_boxes_tick(my_slot, 1);
        sunny_tick(&me, peers, n);
    }
    if (level == W_COLOSSUS) {
        statue_tick(my_slot, 1);
        hockey_tick(&me, others, n_others);
    }
    if (level == W_HURRICOS) h_sample(&me, others, n_others);
    if (level == W_GLACIER && glacier_active()) glacier_sample(my_slot);
    if (skelos_active()) skelos_sample(my_slot, peers, n);
    if (spyro_mp_take_command(line)) cheat_command(line, &me, others, n_others);
    if (speedway_level(level)) {
        speedway_tick(my_slot, n, 0);
        if (n && s_frame % W_PROGRESS == 0) send_progress();
        if (n && s_frame % W_BITS_EVERY == 30) send_bits();
        return;
    }
    while ((len = spyro_mp_net_recv_msg(buf, sizeof(buf), &from)) > 0) {
        ++s_stat_recv;
        apply(buf, len, from, &me, others, n_others);
    }
    if (level == W_HURRICOS) {
        hurricos_tick();
        h_project(my_slot, n);
    }
    if (level == W_GLACIER && glacier_active()) {
        uint32_t george = base + 34 * W_MOBY;
        ice.remote_escort = !we_own(&me, others, n_others,
            rd(george + 12), rd(george + 16), rd(george + 20));
        glacier_project(n);
    }
    if (skelos_active()) skelos_project(&me, peers, n);
    if (breeze_active()) breeze_tick(&me, peers, n);
    if (shores_active()) shores_tick(peers, n);
    if (zephyr_active()) zephyr_tick(&me, others, n_others, peers, n);
    if (scorch_active()) scorch_tick(&me, peers, n);
    if (fracture_active()) fracture_tick(&me, peers, n);
    if (magma_active()) magma_tick(&me, peers, n);
    if (gulp_active()) gulp_tick(&me, others, n_others);
    if (ripto_active()) ripto_tick(&me, others, n_others);
    if (shady_active()) shady_tick(&me, peers, n);
    if (cloud_active()) cloud_tick(&me, others, n_others, peers, n);
    if (marsh_active()) marsh_tick(&me, peers, n);
    if (robo_active()) robo_tick(&me, peers, n);
    if (metro_active()) metro_tick(&me, peers, n);
    if (shots_active()) shots_tick(&me, others, n_others);
    balls_tick(peers, n);
    plants_tick(&me, others, n_others);
    sharks_tick(n_others);
    jar_tick(peers, n);
    plate_tick(n_others);
    if (level == W_SUNNY) {
        sunny_boxes_tick(my_slot, 0);
        sunny_camera();
    }
    shot_tick(n_others);
    hit_tick(my_slot, n_others);
    cannon_tick(n_others);
    if (level == W_COLOSSUS) {
        statue_tick(my_slot, 0);
        if (n && s_frame % 30 == 0) statue_send();
        if (!hk.owner || hockey_remote) hockey_progress();
    }
    if (level == 12) idol_sync(cpu, my_slot);
    tick_glimmer(&me, others, n_others);
    const uint8_t water_before = s_water_finished;
    const uint8_t yeti_before = s_yeti_finished, playing_before = s_yeti_playing;
    const uint8_t remote_fills = sync_water_progress(cpu);
    sync_yeti_progress();
    if (n_others && (s_water_finished != water_before || s_yeti_finished != yeti_before ||
        s_yeti_playing != playing_before || (s_yeti_playing && s_frame % 15 == 0))) send_level_events();
    sync_underwater(cpu, &me, remote_fills);
    run_pay_live(cpu);
    portal_tick(n_others);
    {   /* SPYRO_MP_TEST_PAY=<entry> (tests): pays that Moneybags entry 600 ticks into gameplay */
        static int entry = -2;
        static unsigned frames;
        if (entry == -2) {
            const char* e = getenv("SPYRO_MP_TEST_PAY");
            entry = e && *e ? atoi(e) : -1;
            if (entry >= 0) { fprintf(stdout, "spyro-mp test: will pay Moneybags entry %d\n", entry); fflush(stdout); }
        }
        if (entry >= 0 && entry < W_PAYMENTS && ++frames == 600) {
            const uint32_t e = W_PAY_TABLE + 4u * (uint32_t)entry;
            const uint32_t price = rd16(e), total = psx_mod_read_word(W_TOTAL_GEMS);
            wr16(e + 2, 1);
            psx_mod_write_word(W_TOTAL_GEMS, total > price ? total - price : 0);
            /* and a spawned gem: the first moby past the fixed array stands in */
            const uint32_t m = s_base + (uint32_t)s_count * W_MOBY;
            spyro_mp_world_add_gem(m);
            spyro_mp_world_anim_changed(1, 0xFC, 0);   /* and Glimmer's bridge, as a terrain animation */
            fprintf(stdout, "spyro-mp test: paid Moneybags entry %d (%u gems), flag now %u; spawned gem colour %u\n", entry, price,
                    rd16(e + 2), psx_mod_read_byte(m + 0x49));
            fflush(stdout);
        }
    }
    if (n > 0) send_dyn_gems();
    if (n > 0) sync_container_gems();
    if (n_others) { announce_gems(); announce_despawns(); }
    if (n > 0 && s_frame % W_PROGRESS == 0) send_progress();
    if (n > 0 && s_frame % W_BITS_EVERY == 30) send_bits();
    if (n_others && s_frame % W_SUMMARY == 0) {
        send_summary();
        send_level_events();
    }
    if (n_others && s_frame % W_EVERY == 0) send_owned(&me, others, n_others);
}

static void debug_log(void) {
    static FILE* f;
    static int tried, watch[8], n_watch;
    if (!tried) {
        tried = 1;
        const char* path = getenv("SPYRO_MP_WORLD_LOG");
        if (path && *path) s_test_log = f = fopen(path, "w");
        const char* w = getenv("SPYRO_MP_WORLD_WATCH");
        while (w && *w && n_watch < 8) {
            watch[n_watch++] = atoi(w);
            w = strchr(w, ',');
            if (w) ++w;
        }
    }
    if (!f || s_frame % 60) return;
    const uint32_t level_index = psx_mod_read_word(W_LEVEL_INDEX);
    const int level_gems = level_index < W_LEVELS ? rd(W_LEVEL_GEMS + 4u * level_index) : 0;
    fprintf(f, "gems=%d/%d/%d s%u r%u ", rd(W_TOTAL_GEMS), rd(0x80067660u), level_gems, s_gems_sent, s_gems_recv);
    fprintf(f, "collected=%d bits=%08x ", rd(W_COLLECT_SUM), psx_mod_read_word(W_COLLECTED));
    fprintf(f, "snap n%u big%u rms%.0f max%.0f ", s_snap_n, s_snap_big, s_snap_n ? sqrt((double)s_snap_sum / s_snap_n) : 0.0, sqrt((double)s_snap_max));
    fprintf(f, "prog idol=%d orbs2=%02x tal2=%u total gems=%d orbs=%u r%u m%u ", rd(W_LEVEL_GEMS + 8), psx_mod_read_byte(W_LEVEL_ORBS + 2),
            psx_mod_read_byte(W_TALISMANS + 2), rd(W_TOTAL_GEMS), psx_mod_read_byte(W_TOTAL_ORBS), s_prog_recv, s_prog_merged);
    fprintf(f, "sum s%u r%u g%u desp s%u a%u ", s_sum_sent, s_sum_recv, s_sum_gems, s_desp_sent, s_desp_applied);
    fprintf(f, "dyn s%u r%u pay m%u glimmer=%u drops=%u ", s_dyn_sent, s_dyn_recv, s_pay_merged,
            rd16(W_PAY_TABLE + 4 * 3 + 2), s_drop_spawned);
    fprintf(f, "anim s%u r%u setup=%d shot s%u r%u plates=%d sent=%02x latched=%02x ", s_anim_sent, s_anim_recv, s_setup - s_count,
            s_shot_sent, s_shot_recv, s_plate_n, s_plate_sent, s_plate_latched);
    fprintf(f, "bits s%u r%u m%u visited=%08x idx=%d ", s_bits_sent, s_bits_recv, s_bits_merged, psx_mod_read_word(W_VISITED),
            rd(W_LEVEL_INDEX));
    fprintf(f, "f=%u level=%u mobys=%d sent=%u recv=%u applied=%u gone s/r/a=%u/%u/%u", s_frame, s_level, s_count,
            s_stat_sent, s_stat_recv, s_stat_applied, s_gone_sent, s_gone_recv, s_gone_applied);
    for (int i = 0; i < n_watch; ++i)
        if (s_base && watch[i] < s_count) {
            const uint32_t m = s_base + (uint32_t)watch[i] * W_MOBY;
            fprintf(f, " [%d p%08x %d,%d,%d s%u a%u k%u]", watch[i], psx_mod_read_word(m), rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14),
                    s_sent_n[watch[i]], s_applied_n[watch[i]], s_kept_n[watch[i]]);
        }
    fputc('\n', f);
    fflush(f);
}

static int world_command(const char* args, char* reply, int cap) {
    int n = snprintf(reply, (size_t)cap, "level=%u base=%08x mobys=%d sent=%u msgs recv=%u objects applied=%u gone s/r/a=%u/%u/%u summary s/r=%u/%u gems=%u despawn s/a=%u/%u progress s/r/merged=%u/%u/%u spawned gems s/r=%u/%u payments merged=%u",
                     s_level, s_base, s_count, s_stat_sent, s_stat_recv, s_stat_applied, s_gone_sent, s_gone_recv, s_gone_applied,
                     s_sum_sent, s_sum_recv, s_sum_gems, s_desp_sent, s_desp_applied,
                     s_prog_sent, s_prog_recv, s_prog_merged, s_dyn_sent, s_dyn_recv, s_pay_merged);
    int32_t tp[3];
    int gem;   /* "gem <i>": count gem i as picked up by another player (tests) */
    if (args && sscanf(args, "gem %d", &gem) == 1) s_test_gem = gem + 1;
    if (args && sscanf(args, "tp %d %d %d", &tp[0], &tp[1], &tp[2]) == 3) {
        uint8_t msg[13] = {'T'};
        memcpy(msg + 1, tp, 12);
        spyro_mp_net_send_msg(msg, sizeof(msg));
    }
    int i;   /* "watch <i> <j> ...": per-object sent/applied/kept counts */
    const char* a = args && !strncmp(args, "watch", 5) ? args + 5 : 0;
    while (a && sscanf(a, "%d", &i) == 1 && n < cap - 48) {
        if (i >= 0 && i < s_count)
            n += snprintf(reply + n, (size_t)(cap - n), " [%d s%u a%u k%u]", i, s_sent_n[i], s_applied_n[i], s_kept_n[i]);
        while (*a == ' ') ++a;
        while (*a && *a != ' ') ++a;
    }
    return 0;
}

/* Use the level total behind the HUD for powerup gates during gameplay.
 * The native counter also receives local spirit pickups. Restore its
 * original value plus any increments from this update so a spirit never
 * adds to the shared total a second time on the next tick. */
void spyro_mp_world_update_game(CPUState* cpu) {
    breeze_cart_home();
    shores_before();
    const uint32_t level = psx_mod_read_word(W_LEVEL_ADDR);
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (!level || speedway_level(level) || !tick || psx_mod_read_word(W_STATE_ADDR) != 0 ||
        psx_mod_read_word(W_DEMO_ADDR) || spyro_mp_net_my_slot() < 0) {
        g_mp_api->base(cpu);
        return;
    }
    const uint32_t local = psx_mod_read_word(W_POWERUP_KILLS);
    const uint32_t kills = psx_mod_read_word(W_COLLECT_SUM);
    const uint32_t gate_kills = level == W_CLOUD_TEMPLES && local >= W_CLOUD_GATE_OVERRIDE &&
        kills < W_CLOUD_GATE_OVERRIDE ? W_CLOUD_GATE_OVERRIDE : kills;
    if (gate_kills == local) {
        g_mp_api->base(cpu);
        return;
    }
    psx_mod_write_word(W_POWERUP_KILLS, gate_kills);
    g_mp_api->base(cpu);
    const uint32_t updated = psx_mod_read_word(W_POWERUP_KILLS);
    if (psx_mod_read_word(W_LEVEL_ADDR) == level &&
        psx_mod_read_word(W_LEVEL_TICK) >= tick && updated >= gate_kills)
        psx_mod_write_word(W_POWERUP_KILLS, local + (updated - gate_kills));
}

/* Called by spyro_mp.c: once a tick, and for a debug command. */
void spyro_mp_world_tick(CPUState* cpu) { world_vblank(cpu); }
int spyro_mp_world_command(const char* args, char* reply, int cap) { return world_command(args, reply, cap); }
