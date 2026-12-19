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
 *   u8 'P', u8 0, u16 0, 32 x u32 gems of level n (0x8006AC04 + 4n),
 *   32 bytes orbs of level n (bit flags, 0x80069FD0 + n),
 *   32 bytes talisman of level n (0x8006B264 + n),
 *   37 x u16 Moneybags paid flags (see merge_payments)
 * Gems per level take the larger value and the total (0x800670CC) goes up by
 * the same amount, except for the level we are in (n = [0x80066F54]: its
 * gems are merged by collected moby, including the durable 'B' summary);
 * orb flags are OR'ed and the orb total (0x8006702C) goes up
 * by the new bits; talismans are OR'ed.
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
#include <psx_runtime.h>

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define W_DEMO_ADDR   0x80067024u
#define W_LEVEL_ADDR  0x80066F90u  /* current level id */
#define W_GLIMMER     11u
#define W_IDOL_SPRINGS 12u
#define W_IDOL_FOREMAN 0x124u
#define W_IDOL_FISH 0x19Fu
#define W_IDOL_PLATFORM 0x1E5u
#define W_IDOL_BOARD_SIZE 8u
#define W_IDOL_BOARD_MSG 'I'
#define W_IDOL_BOARD_BYTES (12 + 4 * SPYRO_MP_MAX_PLAYERS)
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
#define W_GLIMMER_LIZARD_TRIGGER 0x244u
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
#define W_YETI_TYPE   0x11Au
#define W_YETI_DEFEATED 0x80066F44u
#define W_YETI_TERRAIN 2u
#define W_COLOSSUS_MONK 0x10Fu
#define W_HOCKEY_OPPONENT 0x113u
#define W_HOCKEY_GOALIE 0x117u
#define W_HOCKEY_PUCK  0x153u
#define W_HURRICOS    21u
#define W_DIODE_TYPE  0x38u
#define W_DIODE_PHASE 0x44u   /* word in the AI block */
#define W_DIODE_PLACING 2u
#define W_AQUARIA     22u
#define W_WATER_SWITCH 0x141u
#define W_SUBMARINE 0xA0u
#define W_SUBMARINE_MONEYBAGS 0x149u
#define W_HUNTER_MANTA 0xACu
#define W_MANTA_HUNTER 0x14Eu
#define W_MANTA_TARGET 0x152u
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
#define W_AQUARIA_SWITCH_MASK 0x07u
#define W_LEVEL_EVENT_BYTES 8
#define W_GROUND_PROBE 0x8003EE84u
#define W_SWIM_PROBE_RETURN 0x8002D07Cu
#define W_PROBE_RESULTS 0x8006AB70u
#define W_PROBE_HIT_WATER 0x8006ABA4u
#define W_SWIM_PROBE_EXTRA_HEIGHT (0x1000u - 0x264u)
#define W_SWIM_PROBE_DEEP_EXTRA_HEIGHT (0x1C00u - 0x264u)
#define W_RELOCATE_SPYRO 0x8001F524u
#define W_AQUARIA_SWIM_ENTRY_RETURN 0x8007BB14u
#define W_IDOL_FISH_RETURN 0x8007EC00u
#define W_IDOL_FOREMAN_RETURN 0x8007F3E0u
#define W_IDOL_FOREMAN_DIALOG_RETURN 0x8007F7DCu
#define W_IDOL_FOREMAN_SCENE_RETURN 0x8007FA94u
#define W_IDOL_TILE_RETURN 0x80082E70u
#define W_IDOL_START_DIALOG_RETURN 0x8007F68Cu
#define W_IDOL_CONTACT 0x8006A134u
#define W_MOBY_SOUND 0x800506ACu
#define W_MOBY_SOUND_ALT 0x80050648u
#define W_WATER_ROOM_MARGIN 0x400
#define W_SET_ACTION 0x800351D8u
#define W_SWIM_UNDERWATER 0x29u
#define W_SWIM_PURCHASE 0x80064682u
#define W_SPYRO_ADDR  0x80069FF0u  /* Spyro x,y,z (s32) */
#define W_MOBYS_PTR   0x80066F14u  /* pointer to the level's moby array */
#define W_MOBY        0x58
#define W_MAX_MOBYS   512
#define W_AI_MAX      256          /* bytes of AI block sent at most */
#define W_SYNC_DIST   16000        /* we send only objects this close to us */
#define W_EVERY       6            /* frames between sends (60 Hz / 6 = 10 Hz) */
#define W_RESEND      30           /* resend an unchanged object after this many sends */
#define W_SUMMARY     120          /* frames between level summaries (2 s) */
#define W_PROGRESS    60           /* frames between progress messages (1 s) */
#define W_LEVELS      32
#define W_LEVEL_INDEX 0x80066F54u  /* n of the current level */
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
static uint8_t s_drop_pending[W_GEM_BYTES], s_drop_sent[W_GEM_BYTES];
static unsigned s_drop_spawned;
static unsigned s_frame;
static unsigned s_gems_sent, s_gems_recv;
static unsigned s_stat_sent, s_stat_recv, s_stat_applied, s_gone_sent, s_gone_recv, s_gone_applied;
static uint16_t s_sent_n[W_MAX_MOBYS], s_applied_n[W_MAX_MOBYS], s_kept_n[W_MAX_MOBYS];
static int s_setup;                       /* s_count .. s_setup: spawned at level setup */
static uint16_t s_setup_type[W_MAX_MOBYS];
static unsigned s_applied_at[W_MAX_MOBYS];   /* s_frame of the last update applied from another player */
static CPUState* s_cpu;                    /* this tick's, for game calls */
static uint32_t s_volume_offset;           /* guest Vec3 passed to the volume mover */
static uint8_t s_water_finished, s_water_applied;
static uint8_t s_yeti_finished;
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
} s_glimmer;
static uint32_t s_water_level_tick;
static uint32_t s_water_surface_ai[2];
static struct {
    uint32_t talker, pressed_tile;
    unsigned platform_frame, fish_frame, tile_frame;
    uint8_t thrown_fish[W_MAX_MOBYS];
} s_idol;
static struct {
    uint32_t ai[W_IDOL_BOARD_SIZE];
    uint32_t revision[SPYRO_MP_MAX_PLAYERS]; /* press count in high bits, cumulative XOR in low byte */
    uint32_t round;
    uint8_t initial;
} s_idol_board;
static void on_water_probe(CPUState* cpu);
static void on_relocate_spyro(CPUState* cpu);
static void on_idol_moby_sound(CPUState* cpu);
static int32_t aquaria_water_plane(void);

static openpete_mod_t* s_self;

int spyro_mp_world_init(openpete_mod_t* self) {
    s_self = self;
    void* view = NULL;
    s_volume_offset = g_mp_api->guest_alloc(self, 3 * sizeof(uint32_t), 4, 0, &view);
    if (!s_volume_offset || !view) return -1;
    memset(view, 0, 3 * sizeof(uint32_t));
    if (g_mp_api->override_addr(self, W_GROUND_PROBE, on_water_probe) != 0) return -1;
    if (g_mp_api->override_addr(self, W_MOBY_SOUND, on_idol_moby_sound) != 0 ||
        g_mp_api->override_addr(self, W_MOBY_SOUND_ALT, on_idol_moby_sound) != 0) return -1;
    return g_mp_api->override_addr(self, W_RELOCATE_SPYRO, on_relocate_spyro);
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

static void scan(uint32_t base, uint16_t level) {
    static uint32_t ptrs[W_MAX_MOBYS];
    s_base = base;
    s_level = level;
    s_count = 0;
    memset(&s_idol, 0, sizeof s_idol);
    memset(&s_idol_board, 0, sizeof s_idol_board);
    unsigned idol_blocks = 0;
    s_water_applied = 0;
    s_water_level_tick = 0;
    memset(s_water_surface_ai, 0, sizeof s_water_surface_ai);
    memset(s_local_actor, 0, sizeof s_local_actor);
    memset(&s_glimmer, 0, sizeof s_glimmer);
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
            /* the last block (or one followed by the moby array) */
            if (p < base && p + len > base) len = base - p;
        }
        s_ai_len[i] = (uint16_t)(len & ~3u);
        s_ai_ptr[i] = p;
        const uint32_t type = moby_type(m);
        if (level == W_IDOL_SPRINGS && type == W_IDOL_PLATFORM && idol_blocks < W_IDOL_BOARD_SIZE &&
            len >= 0x10 && in_ram(p)) {
            s_idol_board.ai[idol_blocks] = p;
            s_idol_board.initial |= (uint8_t)((rd16(p + 2) & 1u) << idol_blocks++);
        }
        if (level == W_COLOSSUS && type == W_YETI_TYPE && len >= 0x30)
            mark_local_links(i, p, 0x24, 0x2C);
        if (level == W_COLOSSUS && type == W_COLOSSUS_MONK && len >= 0x68 &&
            psx_mod_read_byte(p) == 5)
            mark_local_links(i, p, 0x5C, 0x64);
        if (level == W_AQUARIA && type == W_HUNTER_MANTA && len >= 0x18)
            mark_local_links(i, p, 0x14, 0x14);
        /* gems: only changes from here on (no first send, no resends) */
        s_sent_hash[i] = moby_type(base + (uint32_t)i * W_MOBY) == 1 ? hash_object(base + (uint32_t)i * W_MOBY, 0) : 0;
        s_sent_age[i] = 0;
        s_gem_done[i] = 0;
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

/* These scripts drive local camera or player state. Their shared effects
 * travel through the level event or purchase summaries. */
static int local_script_actor(int i, uint32_t type) {
    if (s_local_actor[i]) return 1;
    if (s_level == W_IDOL_SPRINGS && type == W_IDOL_PLATFORM && s_idol_board.ai[W_IDOL_BOARD_SIZE - 1])
        return 1;
    if (s_level == W_GLIMMER) {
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
        case W_GLIMMER_LIZARD_TRIGGER:
            return 1;
        default:
            return 0;
        }
    }
    if (s_level == W_COLOSSUS) return type == W_YETI_TYPE || type == W_HOCKEY_PUCK;
    return s_level == W_AQUARIA && (type == W_WATER_SWITCH || type == W_SUBMARINE ||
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

static int we_own(const Player* me, const Player* others, int n, int32_t x, int32_t y, int32_t z) {
    const int64_t mine = dist2(me, x, y, z);
    for (int i = 0; i < n; ++i) {
        const int64_t d = dist2(&others[i], x, y, z);
        if (d < mine || (d == mine && others[i].slot < me->slot)) return 0;
    }
    return 1;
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
#define W_CLOUD_TEMPLES 52u
#define W_CLOUD_GATE_OVERRIDE 30u   /* native demo setup at 0x80074660 */
static int despawned(uint32_t m) { return psx_mod_read_byte(m + 0x48) == W_DESPAWNED; }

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

static void despawn_local(int i) {
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
    if (local_script_actor(i, moby_type(m))) return;
    if (i >= s_count) {
        if (!tracked(i) || gone_byte(m) || !s_cpu) return;
        despawn_spawned(m);
        s_desp_done[i] = 1;
        ++s_desp_applied;
        return;
    }
    if (despawned(m) || m >= psx_mod_read_word(W_ARRAY_END)) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    mark_collected(i);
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
        if (s_desp_done[i] || type == 1 || local_script_actor(i, type) || !despawned_i(i)) continue;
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
#define W_SPAWN_FN_PTR  0x800670B4u
#define W_SPAWN_NEXT    0x80066FD4u
#define W_SPAWN_LIMIT   0x80066FB4u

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

void spyro_mp_world_add_gem(uint32_t gem) {
    if (!s_base || gem < s_base + (uint32_t)s_count * W_MOBY || !in_ram(gem) || spyro_mp_net_my_slot() < 0) return;
    uint8_t m[10] = { 'H', psx_mod_read_byte(gem + 0x49) };
    memcpy(m + 2, &s_level, 2);
    memcpy(m + 4, &s_base, 4);
    m[8] = psx_mod_read_byte(gem + 0x3A);
    queue_rel(m);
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

static int local_terrain_anim(uint32_t id) {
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

void spyro_mp_world_anim_changed(uint32_t id, uint32_t and_mask, uint32_t or_bits) {
    if (s_anim_remote || !s_base || spyro_mp_net_my_slot() < 0 || psx_mod_read_word(W_STATE_ADDR) != 0 ||
        psx_mod_read_word(W_LEVEL_TICK) < W_ANIM_QUIET)
        return;
    if (local_terrain_anim(id)) return;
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

static int idol_foreman_role(uint32_t moby, uint32_t type) {
    if (type != W_IDOL_FOREMAN) return 0;
    const uint32_t ai = psx_mod_read_word(moby);
    if (!in_ram(ai)) return 0;
    const int role = psx_mod_read_byte(ai);
    return role >= 3 && role <= 5 ? role : 0;
}

static int idol_platforms_yellow(void) {
    for (int i = 0; i < s_count; ++i) {
        const uint32_t moby = s_base + (uint32_t)i * W_MOBY;
        if (moby_type(moby) != W_IDOL_PLATFORM) continue;
        const uint32_t ai = psx_mod_read_word(moby);
        if (!in_ram(ai) || rd16(ai) != 1) return 0;
    }
    return 1;
}

static uint8_t idol_board_read(void) {
    uint8_t colors = 0;
    for (unsigned i = 0; i < W_IDOL_BOARD_SIZE; ++i)
        colors |= (uint8_t)((rd16(s_idol_board.ai[i]) & 1u) << i);
    return colors;
}

static uint8_t idol_board_colors(void) {
    uint8_t colors = s_idol_board.initial;
    for (unsigned i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i)
        colors ^= (uint8_t)s_idol_board.revision[i];
    return colors;
}

static void idol_board_press(int slot) {
    if (!s_idol_board.ai[W_IDOL_BOARD_SIZE - 1]) return;
    /* The native press has already flipped all three blocks. Publish that
     * change as one XOR mask, with a cumulative revision for retransmits. */
    const uint8_t colors = idol_board_read();
    const uint8_t changed = colors ^ idol_board_colors();
    s_idol_board.revision[slot] = (s_idol_board.revision[slot] + 0x100u) ^ changed;
    if (test_mode_log())
        fprintf(s_test_log, "idol: board press slot=%d change=%02x colors=%02x\n", slot, changed, colors);
}

static void idol_board_check_reset(int slot) {
    if (!s_idol_board.ai[W_IDOL_BOARD_SIZE - 1] || idol_board_colors() == s_idol_board.initial ||
        idol_board_read() != s_idol_board.initial) return;
    /* Foreman's native reset restores the preset colors in one pass. */
    s_idol_board.round = (s_idol_board.round / SPYRO_MP_MAX_PLAYERS + 1) * SPYRO_MP_MAX_PLAYERS + slot;
    memset(s_idol_board.revision, 0, sizeof s_idol_board.revision);
    s_idol.platform_frame = 0;
    test_log_line("idol: platform board reset");
}

static void idol_board_send(void) {
    if (!s_idol_board.ai[W_IDOL_BOARD_SIZE - 1]) return;
    uint8_t msg[W_IDOL_BOARD_BYTES] = { W_IDOL_BOARD_MSG };
    int len = 4;
    put32(msg, &len, s_base);
    put32(msg, &len, s_idol_board.round);
    for (unsigned i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i)
        put32(msg, &len, s_idol_board.revision[i]);
    spyro_mp_net_send_msg(msg, len);
}

static void idol_board_apply(const uint8_t* msg) {
    if (s_level != W_IDOL_SPRINGS || !s_idol_board.ai[W_IDOL_BOARD_SIZE - 1]) return;
    uint32_t base, round;
    memcpy(&base, msg + 4, sizeof base);
    memcpy(&round, msg + 8, sizeof round);
    if (base != s_base || round < s_idol_board.round) return;
    int updated = round > s_idol_board.round;
    if (updated) {
        s_idol_board.round = round;
        memset(s_idol_board.revision, 0, sizeof s_idol_board.revision);
    }
    for (unsigned i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i) {
        uint32_t revision;
        memcpy(&revision, msg + 12 + 4 * i, sizeof revision);
        if ((revision >> 8) <= (s_idol_board.revision[i] >> 8)) continue;
        s_idol_board.revision[i] = revision;
        updated = 1;
    }
    if (!updated) return;
    const uint8_t colors = idol_board_colors();
    if (colors != UINT8_MAX) s_idol.platform_frame = 0;
    for (unsigned i = 0; i < W_IDOL_BOARD_SIZE; ++i)
        wr16(s_idol_board.ai[i], (colors >> i) & 1u);
    if (test_mode_log()) fprintf(s_test_log, "idol: board merged colors=%02x\n", colors);
}

static int idol_fish_goal(uint32_t ai) {
    const unsigned goal = rd16(ai + 0x10);
    return goal && rd16(ai + 8) == 0 && rd16(ai + 0xA) == 0 &&
        rd16(ai) + rd16(ai + 2) + rd16(ai + 4) + rd16(ai + 6) >= (int)goal;
}

static int idol_tiles_selected(uint32_t ai, uint32_t tile_ai) {
    const unsigned selected = rd16(tile_ai);
    for (unsigned i = 0; i < 6; ++i)
        if (i != selected && rd16(ai + 2 * i) != 1) return 0;
    return 1;
}

static void on_idol_moby_sound(CPUState* cpu) {
    const int slot = spyro_mp_net_my_slot();
    if (s_level == W_IDOL_SPRINGS && s_base &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_IDOL_SPRINGS && slot >= 0) {
        const uint32_t moby = cpu->a0;
        const unsigned i = (moby - s_base) / W_MOBY;
        if (moby >= s_base && i < (unsigned)s_count && moby == s_base + i * W_MOBY) {
            switch (cpu->ra) {
            case 0x800827DCu:  /* A local step changes the platform colours. */
                idol_board_press(slot);
                s_idol.platform_frame = idol_platforms_yellow() ? s_frame : 0;
                break;
            case 0x8008128Cu:  /* A flamed fish begins its throw. */
                s_idol.thrown_fish[i] = 1;
                break;
            case 0x800816B0u:  /* The fish was swallowed. */
            case 0x800819F0u:
                if (cpu->ra == 0x800816B0u || idol_fish_goal(cpu->s4))
                    s_idol.fish_frame = s_idol.thrown_fish[i] ? s_frame : 0;
                s_idol.thrown_fish[i] = 0;
                break;
            case 0x80082CE4u:  /* The tile begins its press animation. */
                if (psx_mod_read_word(W_IDOL_CONTACT) == moby) {
                    s_idol.pressed_tile = moby;
                    if (idol_tiles_selected(cpu->s4, cpu->s2)) s_idol.tile_frame = s_frame;
                }
                break;
            case 0x80082DA4u:  /* The press finished without relocating Spyro. */
                if (s_idol.pressed_tile == moby) s_idol.pressed_tile = 0;
                break;
            }
        }
    }
    g_mp_api->base(cpu);
}

static int idol_recent(unsigned frame) {
    return frame && s_frame - frame <= 300;
}

static int idol_local_relocation(const CPUState* cpu) {
    switch (cpu->ra) {
    case W_IDOL_FISH_RETURN:
        return idol_recent(s_idol.fish_frame);
    case W_IDOL_FOREMAN_RETURN:
        return idol_foreman_role(cpu->s3, W_IDOL_FOREMAN) == 3 ?
            idol_recent(s_idol.platform_frame) : idol_recent(s_idol.fish_frame);
    case W_IDOL_FOREMAN_DIALOG_RETURN:
        return s_idol.talker == cpu->s3;
    case W_IDOL_FOREMAN_SCENE_RETURN:
        return idol_recent(s_idol.tile_frame);
    case W_IDOL_TILE_RETURN:
        if (s_idol.pressed_tile != cpu->s3) return 0;
        s_idol.pressed_tile = 0;
        if (idol_tiles_selected(cpu->s4, cpu->s2)) s_idol.tile_frame = s_frame;
        return 1;
    default:
        return 1;
    }
}

static void on_relocate_spyro(CPUState* cpu) {
    const uint32_t level = psx_mod_read_word(W_LEVEL_ADDR);
    const int online = spyro_mp_net_my_slot() >= 0;
    if (online && level == W_IDOL_SPRINGS) {
        const int local = idol_local_relocation(cpu);
        const int scripted = cpu->ra == W_IDOL_FISH_RETURN || cpu->ra == W_IDOL_FOREMAN_RETURN ||
            cpu->ra == W_IDOL_FOREMAN_DIALOG_RETURN || cpu->ra == W_IDOL_FOREMAN_SCENE_RETURN ||
            cpu->ra == W_IDOL_TILE_RETURN;
        if (scripted && test_mode_log()) {
            fprintf(s_test_log, "idol: relocation return=%08x local=%d\n", cpu->ra, local);
            fflush(s_test_log);
        }
        if (cpu->ra == W_IDOL_FOREMAN_DIALOG_RETURN && local) s_idol.talker = 0;
        if (!local && (cpu->ra == W_IDOL_TILE_RETURN || cpu->ra == W_IDOL_FOREMAN_DIALOG_RETURN)) return;
        if (!local) {
            /* Shared completion scripts still need their camera transition. */
            cpu->a0 = W_SPYRO_ADDR;
            cpu->a1 = psx_mod_read_byte(W_SPYRO_ADDR + 0x0E);
        }
    }
    if (online && level == W_AQUARIA && cpu->ra == W_AQUARIA_SWIM_ENTRY_RETURN) {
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
            psx_mod_write_byte(m + 0x48, 2);
            psx_mod_write_byte(m + 0x49, 3);
            psx_mod_write_byte(m + 0x4A, 0);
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

/* A remote fill can leave Spyro well below the surface. Start a dive in
 * place once, then let the usual swimming controls handle surfacing. The
 * final flood has no lower surface and also covers the return window. */
static void sync_underwater(CPUState* cpu, const Player* me, uint8_t remote_fills) {
    if (s_level != W_AQUARIA || !rd16(W_SWIM_PURCHASE) || me->z < 0 ||
        psx_mod_read_word(W_SPYRO_ADDR + 0x58) > 1) return;
    const int submerged = s_water_applied & W_AQUARIA_FINAL_FLOOD
        ? me->z < W_AQUARIA_FLOOD_CEILING
        : remote_fills && aquaria_water_plane() > me->z + 0x400;
    if (!submerged) return;
    const CPUState original = *cpu;
    cpu->a0 = W_SWIM_UNDERWATER;
    g_mp_api->call(cpu, W_SET_ACTION);
    *cpu = original;
}

/* The Yeti's idle script checks the defeated flag before its local room
 * trigger. It restores the rock, terrain and actors via the native branch
 * at 0x80081CA4 without requesting a camera or moving the local Spyro. */
static void sync_yeti_progress(void) {
    if (s_level != W_COLOSSUS) return;
    if (psx_mod_read_byte(W_YETI_DEFEATED) == 1) s_yeti_finished = 1;
    else if (s_yeti_finished) psx_mod_write_byte(W_YETI_DEFEATED, 1);
}

static void send_level_events(void) {
    const uint8_t completed = s_level == W_AQUARIA ? s_water_finished
        : s_level == W_COLOSSUS ? s_yeti_finished : 0;
    if (!completed) return;
    uint8_t msg[W_LEVEL_EVENT_BYTES] = { 'U', completed };
    memcpy(msg + 2, &s_level, 2);
    memcpy(msg + 4, &s_base, 4);
    spyro_mp_net_send_msg(msg, sizeof msg);
}

/* Dialogs. An NPC whose state another player streams to us (Zoe after her
 * checkpoint zap in Glimmer) reached, here too, the point where her AI
 * starts her next dialog (StartDialog 0x80015BE4), so it opened for every
 * player in the level. A dialog is refused for a moby updated from another
 * player in the last W_TALK_REMOTE frames: its state is that player's, so
 * is the dialog. The player who talks to an NPC is the one closest to it,
 * who owns it and gets no updates for it. Returns 1 to refuse. */
#define W_TALK_REMOTE 300   /* 5 s: the talker sends nothing while its dialog is open */
int spyro_mp_world_refuse_dialog(uint32_t moby, uint32_t return_addr) {
    if (!s_base || moby < s_base || (moby - s_base) % W_MOBY) return 0;
    const int i = (int)((moby - s_base) / W_MOBY);
    if (i < s_count && s_level == W_IDOL_SPRINGS &&
        return_addr == W_IDOL_START_DIALOG_RETURN && idol_foreman_role(moby, moby_type(moby))) {
        /* This call follows the native local input check at 0x8007F57C. */
        s_idol.talker = moby;
        test_log_line("idol: local Foreman dialogue accepted");
        return 0;
    }
    return i < s_setup && s_applied_at[i] && s_frame - s_applied_at[i] <= W_TALK_REMOTE;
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

static void merge_payments(const uint8_t* theirs) {
    for (int k = 0; k < W_PAYMENTS; ++k) {
        uint16_t paid; memcpy(&paid, theirs + 2 * k, 2);
        const uint32_t e = W_PAY_TABLE + 4u * (uint32_t)k;
        const int16_t price = (int16_t)rd16(e);
        if (!paid || rd16(e + 2) || price <= 0) continue;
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
        else if (type != 1 && !local_script_actor(i, type) && despawned(m))
            msg[10 + bytes + (i >> 3)] |= (uint8_t)(1u << (i & 7));
    }
    if (spyro_mp_net_send_msg(msg, 10 + 2 * bytes)) ++s_sum_sent;
}

static unsigned s_prog_sent, s_prog_recv, s_prog_merged;
static unsigned s_snap_n, s_snap_big;
static uint64_t s_snap_sum;
static int64_t s_snap_max;

static void send_progress(void) {
    uint8_t msg[W_PROGRESS_LEN] = {'P'};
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

static void send_bits(void) {
    static uint8_t msg[W_BITS_LEN];
    memset(msg, 0, sizeof(msg));
    msg[0] = 'B';
    for (int n = 0; n < W_LEVELS; ++n) msg[4 + n] = psx_mod_read_byte(W_VISITED + (uint32_t)n);
    for (int k = 0; k < 8 * W_LEVELS; ++k) {
        const uint32_t w = psx_mod_read_word(W_GEM_BITS + 4u * (uint32_t)k);
        memcpy(msg + 4 + W_LEVELS + 4 * k, &w, 4);
    }
    if (spyro_mp_net_send_msg(msg, sizeof(msg))) ++s_bits_sent;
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
                if (!(missing & (1u << bit)) || s_gem_colour[key] == W_NO_COLOUR) continue;
                if (count_gem(s_gem_colour[key], key, 0)) {
                    if (s_setup_type[key] == 1) s_gem_done[key] = 1;
                    remove_gem_source(key);
                    ++s_bits_merged;
                }
            }
        }
    }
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
        const uint8_t orbs = psx_mod_read_byte(W_LEVEL_ORBS + (uint32_t)n);
        const uint8_t new_orbs = (uint8_t)(msg[4 + 4 * W_LEVELS + n] & ~orbs);
        if (new_orbs) {
            psx_mod_write_byte(W_LEVEL_ORBS + (uint32_t)n, (uint8_t)(orbs | new_orbs));
            psx_mod_write_byte(W_TOTAL_ORBS, (uint8_t)(psx_mod_read_byte(W_TOTAL_ORBS) + popcount8(new_orbs)));
            ++s_prog_merged;
        }
        const uint8_t tal = msg[4 + 5 * W_LEVELS + n];
        if (tal && !psx_mod_read_byte(W_TALISMANS + (uint32_t)n)) {
            psx_mod_write_byte(W_TALISMANS + (uint32_t)n, tal);
            ++s_prog_merged;
        }
    }
    merge_payments(msg + 4 + 6 * W_LEVELS);
}

static void send_owned(const Player* me, const Player* others, int n_others) {
    static uint8_t msg[SPYRO_MP_MSG_MAX];
    int len = 0, count = 0;
    for (int i = 0; i < s_setup; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        const uint32_t type = moby_type(m);
        if (type == 1 || type == 200 || type == 0x78 || local_script_actor(i, type) ||
            gone_byte(m) || !tracked(i)) continue;
        const uint32_t p = psx_mod_read_word(m);
        const int gone = i < s_count && !in_ram(p);
        const int32_t x = rd(m + 0x0C), y = rd(m + 0x10), z = rd(m + 0x14);
        if (dist2(me, x, y, z) > (int64_t)W_SYNC_DIST * W_SYNC_DIST) continue;
        if (!we_own(me, others, n_others, x, y, z)) continue;
        const int ai = gone ? 0 : s_ai_len[i];
        const uint32_t h = hash_object(m, ai);
        if (h == s_sent_hash[i] && (moby_type(m) == 1 || ++s_sent_age[i] < W_RESEND)) continue;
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
        for (int off = 0; off < ai; off += 4) put32(msg, &len, psx_mod_read_word(p + (uint32_t)off));
        ++count;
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
        we_own(me, others, n_others, x, y, z)) {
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
        if (we_own(me, others, n_others, rd(mole + 0x0C), rd(mole + 0x10), rd(mole + 0x14))) {
            if (s_frame % 60 == 0) glimmer_reject(from, "owner", step, wp, ai, lstate);
            return;
        }
        keep = step == (local >> 16);
    } else {
        if (remote == local && (lstate == 2 || lstate == 21) && mb[0x48] == 0) keep = 1;   /* closes the walk at the lizard stop */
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

static void apply(const uint8_t* msg, int len, int from, const Player* me, const Player* others, int n_others) {
    if (len == W_IDOL_BOARD_BYTES && msg[0] == W_IDOL_BOARD_MSG) { idol_board_apply(msg); return; }
    if (len >= 6 && msg[0] == W_GLIMMER_MSG) { glimmer_apply(msg, len, from, me, others, n_others); return; }
    if (len == W_LEVEL_EVENT_BYTES && msg[0] == 'U') {
        uint16_t level;
        uint32_t base;
        memcpy(&level, msg + 2, 2);
        memcpy(&base, msg + 4, 4);
        if (level == s_level && base == s_base) {
            if (level == W_AQUARIA) s_water_finished |= msg[1] & W_AQUARIA_SWITCH_MASK;
            if (level == W_COLOSSUS) s_yeti_finished |= msg[1] & 1u;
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
    if (len == W_PROGRESS_LEN && msg[0] == 'P') { merge_progress(msg); return; }
    if (len == W_BITS_LEN && msg[0] == 'B') { merge_bits(msg); return; }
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
        if (local_script_actor(idx, type)) continue;
        if (gone_byte(m) || src[0x48] >= 0xFDu) continue;   /* 'D' does those */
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
        /* Phase 2 drives the local Spyro's placement animation. Keep it on
         * the player who started it and resume syncing when the diode lands.
         * Phase 3 and the terrain animation still open the shared gate. */
        if (level == W_HURRICOS && type == W_DIODE_TYPE) {
            uint32_t remote_phase = 0;
            if (!gone && ai >= W_DIODE_PHASE + sizeof remote_phase)
                memcpy(&remote_phase, src + W_MOBY + W_DIODE_PHASE, sizeof remote_phase);
            if (remote_phase == W_DIODE_PLACING ||
                (in_ram(p) && psx_mod_read_word(p + W_DIODE_PHASE) == W_DIODE_PLACING)) continue;
        }
        /* The sender thought it was the closest; if we see ourselves closer,
         * we keep ours (and send it). */
        if (we_own(me, others, n_others, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14))) { ++s_kept_n[idx]; continue; }
        const int idol_foreman = level == W_IDOL_SPRINGS && idol_foreman_role(m, type);
        const uint8_t local_state = psx_mod_read_byte(m + 0x48);
        const int local_dialog = idol_foreman && (local_state == 1 || local_state == 2);
        const int remote_dialog = idol_foreman && (src[0x48] == 1 || src[0x48] == 2);
        if (local_dialog) continue;
        if (level == W_IDOL_SPRINGS) {
            if (type == W_IDOL_FISH && src[0x48] >= 5 && local_state < 5)
                s_idol.thrown_fish[idx] = 0;
            if (type >= 0x223 && type <= 0x228 && src[0x48] == 2 && local_state != 2) {
                if (s_idol.pressed_tile == m) s_idol.pressed_tile = 0;
                s_idol.tile_frame = 0;
            }
        }
        ++s_applied_n[idx];
        s_applied_at[idx] = s_frame ? s_frame : 1;
        {   /* how far the update moves it (smoothing stats) */
            int32_t nx, ny, nz; memcpy(&nx, src + 0x0C, 4); memcpy(&ny, src + 0x10, 4); memcpy(&nz, src + 0x14, 4);
            const int64_t dx = nx - rd(m + 0x0C), dy = ny - rd(m + 0x10), dz = nz - rd(m + 0x14);
            const int64_t d2 = dx * dx + dy * dy + dz * dz;
            if (d2 > 0) { ++s_snap_n; s_snap_sum += (uint64_t)d2; if (d2 > s_snap_max) s_snap_max = d2; if (d2 > 200 * 200) ++s_snap_big; }
        }
        s_gone_applied += gone;
        /* Never the bucket link: +0x04 (next moby in the bucket list) and the
         * word at +0x34 (bucket index; +0x36 is the type, the same on both).
         * They describe OUR lists; the sender's values leave the moby in a
         * list its index does not name, and the game's next relink
         * (0x80041538) or Despawn walks that list forever without finding it.
         * With our own index the game moves it to the right bucket itself
         * once the new position is in another sector. */
        for (uint32_t off = (gone || !in_ram(p)) ? 0 : 4; off < W_MOBY; off += 4) {
            if (off == 0x04 || off == 0x34) continue;
            if (remote_dialog && (off == 0x3C || off == 0x40)) continue;
            uint32_t w; memcpy(&w, src + off, 4);
            if (remote_dialog && off == 0x48)
                w = (w & ~0xFFu) | local_state;
            psx_mod_write_word(m + off, w);
        }
        if (!gone)
            for (int off = 0; off < ai; off += 4) {
                if (idol_foreman && off == 4) continue;  /* local dialogue cursor and scene mode */
                uint32_t w; memcpy(&w, src + W_MOBY + off, 4);
                psx_mod_write_word(sp + (uint32_t)off, w);
            }
        s_sent_hash[idx] = hash_object(m, gone ? 0 : ai);   /* not ours to resend as changed */
        ++s_stat_applied;
    }
}

static void debug_log(void);
static volatile int s_test_gem;

void spyro_mp_world_reset(void) {
    s_base = 0;
    s_test_gem = 0;
    s_water_finished = 0;
    s_yeti_finished = 0;
    memset(s_pay_live, 0, sizeof s_pay_live);
    memset(s_dyn, 0, sizeof s_dyn);
    memset(s_dyn_seen_n, 0, sizeof s_dyn_seen_n);
    memset(s_dyn_seen_at, 0, sizeof s_dyn_seen_at);
    memset(&s_glimmer, 0, sizeof s_glimmer);
    memset(&s_idol, 0, sizeof s_idol);
    memset(&s_idol_board, 0, sizeof s_idol_board);
}

static void world_vblank(CPUState* cpu) {
    static uint8_t buf[SPYRO_MP_MSG_MAX];
    ++s_frame;
    s_cpu = cpu;
    if (s_test_gem) {
        const int g = s_test_gem - 1;
        s_test_gem = 0;
        if (g < s_count && moby_type(s_base + (uint32_t)g * W_MOBY) == 1 && !gem_picked(s_base + (uint32_t)g * W_MOBY)) pick_gem(g);
    }
    debug_log();
    const int my_slot = spyro_mp_net_my_slot();
    const uint32_t state = psx_mod_read_word(W_STATE_ADDR);
    const uint16_t level = (uint16_t)psx_mod_read_word(W_LEVEL_ADDR);
    const uint32_t base = psx_mod_read_word(W_MOBYS_PTR);
    /* A death can reload Aquaria at the same addresses. The progress lives
     * for the whole visit, while the applied projection belongs to one load. */
    if (my_slot < 0 || (level && level != W_AQUARIA)) s_water_finished = 0;
    if (my_slot < 0 || (level && level != W_COLOSSUS)) s_yeti_finished = 0;
    int from, len;
    const int demo = psx_mod_read_word(W_DEMO_ADDR) != 0;
    if (my_slot < 0 || demo || state != 0 || !level || !in_ram(base)) {
        /* Paused or talking in the same level: gems picked up meanwhile by
         * the others still count (only the counters are written). */
        const int same = my_slot >= 0 && !demo && level && s_base && base == s_base && level == s_level;
        if (!same) s_base = 0;
        while ((len = spyro_mp_net_recv_msg(buf, sizeof(buf), &from)) > 0)
            if (same && (buf[0] == 'G' || buf[0] == 'H' || buf[0] == 'A' || buf[0] == 'J' || buf[0] == 'U' || buf[0] == W_GLIMMER_MSG))
                apply(buf, len, from, 0, 0, 0);
        if (same) {
            send_dyn_gems();
            glimmer_send_finished();
            if ((state == 1 || state == 4) && s_frame % W_SUMMARY == 0) send_level_events();
        }
        return;
    }
    if (base != s_base || level != s_level) scan(base, level);
    if (level == W_IDOL_SPRINGS) idol_board_check_reset(my_slot);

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

    while ((len = spyro_mp_net_recv_msg(buf, sizeof(buf), &from)) > 0) {
        ++s_stat_recv;
        apply(buf, len, from, &me, others, n_others);
    }
    tick_glimmer(&me, others, n_others);
    const uint8_t water_before = s_water_finished;
    const uint8_t yeti_before = s_yeti_finished;
    const uint8_t remote_fills = sync_water_progress(cpu);
    sync_yeti_progress();
    if (n_others && (s_water_finished != water_before || s_yeti_finished != yeti_before)) send_level_events();
    sync_underwater(cpu, &me, remote_fills);
    run_pay_live(cpu);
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
    if (level == W_IDOL_SPRINGS && n_others && s_frame % W_EVERY == 0) idol_board_send();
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
    fprintf(f, "anim s%u r%u setup=%d ", s_anim_sent, s_anim_recv, s_setup - s_count);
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
    const uint32_t level = psx_mod_read_word(W_LEVEL_ADDR);
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (!level || !tick || psx_mod_read_word(W_STATE_ADDR) != 0 ||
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
