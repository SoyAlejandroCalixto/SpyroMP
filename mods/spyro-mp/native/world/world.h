/* Spyro 2 multiplayer - shared world: what its parts use from each other.
 *
 * Modelled on sm64coopdx: every player runs the game's own AI for every object
 * ("moby"), and the player closest to an object owns it. Everyone works that out from
 * the players' positions, so it needs no messages of its own.
 *
 *   world.c         the tick, the life cycle of a level and the message dispatch
 *   level.h         what a level can add, see levels/
 *   objects.c       ownership, snapshots and despawns
 *   moby.c          operations on one object
 *   player_shots.c  what Spyro fires, and who holds what it hit
 *   gems.c          gems and their containers
 *   progress.c      orbs, talismans, payments and the guidebook
 *   events.c        events that must arrive, and each level's permanent changes
 *   terrain.c       doors, bridges and other terrain animations
 *   portals.c       the homeworld portals
 *   speedway.c      the speedways, which share nothing else
 *   talk.c          conversations
 *   natives.c       native functions that several levels override
 *   commands.c      the chat commands and the room's cheats
 *   debug.c         test log and debug server
 *
 * levels/ has one file per level, and actors/ the objects that several levels share.
 * Most messages start with u8 tag, u8 value, u16 level, u32 moby array address. The
 * array's address also tells two loads of a level apart. */
#pragma once
#include "mod_plugins.h"
#include "spyro_mp_net.h"
#include "spyro_mp_text.h"
#include "spyro_mp_world.h"
#include <psx_runtime.h>

#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- levels: what W_LEVEL_ADDR holds ---- */

#define W_SUMMER_FOREST      10
#define W_GLIMMER            11u
#define W_IDOL               12           /* Idol Springs */
#define W_COLOSSUS           13u
#define W_HURRICOS           21u
#define W_AQUARIA            22u
#define W_SUNNY              23u
#define W_OCEAN              25u          /* Ocean Speedway */
#define W_CRUSH              26           /* Crush's Dungeon */
#define W_AUTUMN_PLAINS      30
#define W_SKELOS             31
#define W_GLACIER            32
#define W_BREEZE             33
#define W_ZEPHYR             34
#define W_METRO              35u          /* Metro Speedway */
#define W_SCORCH             41
#define W_SHADY              42
#define W_MAGMA              43
#define W_FRACTURE           44
#define W_ICY                45u          /* Icy Speedway */
#define W_GULP               46           /* Gulp's Overlook */
#define W_TUNDRA             50           /* Winter Tundra */
#define W_MARSH              51
#define W_CLOUD_TEMPLES      52
#define W_CANYON             55u          /* Canyon Speedway */
#define W_ROBOTICA           61
#define W_METROPOLIS         62
#define W_DRAGON_SHORES      65
#define W_RIPTO              66           /* Ripto's Arena */

/* ---- the game's memory (see games/spyro-2/RAM_MAP.md) ---- */

/* The level and its state */
#define W_LEVEL_ADDR         0x80066F90u  /* current level id */
#define W_LEVEL_INDEX        0x80066F54u  /* 0..31: the n of the tables below */
#define W_LEVEL_TICK         0x80067008u  /* ticks since it was loaded */
#define W_STATE_ADDR         0x800681C8u  /* game state, 0 = gameplay */
#define W_DEMO_ADDR          0x80067024u  /* attract mode */

/* Objects */
#define W_MOBYS_PTR          0x80066F14u  /* pointer to the level's moby array */
#define W_MOBY               0x58         /* bytes of one */
#define W_ARRAY_END          0x800670BCu  /* end of the level's fixed moby array */
#define W_BUCKETS            0x80067174u  /* lists of the objects by position */
#define W_DESPAWNED          0xFDu        /* byte +0x48 after Despawn (0x8004132C) */
#define W_DESPAWN_FN         0x8004132Cu
#define W_SPAWN_FN_PTR       0x800670B4u
#define W_SPAWN_NEXT         0x80066FD4u
#define W_SPAWN_LIMIT        0x80066FB4u
#define W_COLLECTED          0x80067190u  /* collected bits of the level, one per moby index */
#define W_COLLECT_SUM        0x80066FB0u  /* += byte +0x53 & 0x7F per collected moby */
#define W_STATE_COPY         0x70u        /* of ours, for +0x48: a state the native updates ignore */

/* Spyro */
#define W_SPYRO_ADDR         0x80069FF0u  /* Spyro x,y,z (s32) */
#define W_HELD_MOBY          0x8006A138u  /* in the local Spyro's mouth, or on its way */
#define W_MOUTH_STATE        0x8006A15Cu  /* 1 and 2 grab, 3 holds, 4 spits */
#define W_MOUTH_TIMER        0x8006A164u

/* What the save keeps, by level index */
#define W_LEVEL_GEMS         0x8006AC04u  /* + 4n: gems of level n */
#define W_GEM_BITS           0x8006AC84u  /* + W_GEM_BYTES * n */
#define W_GEM_VALUES         0x80064428u  /* 1, 2, 5, 10, 25 by colour */
#define W_LEVEL_ORBS         0x80069FD0u  /* + n: orb flags of level n */
#define W_TALISMANS          0x8006B264u  /* + n: 1 = talisman of level n */
#define W_VISITED            0x8006B084u  /* byte per level index: 1 = visited */
#define W_LEVEL_TARGET       0x800647F4u  /* byte per level: all its gems = 100 * this */
#define W_ORB_TARGET         0x800648D4u  /* byte per level: its orb flags when all are found */
#define W_TOTAL_GEMS         0x800670CCu
#define W_TOTAL_ORBS         0x8006702Cu  /* byte */
#define W_LEVEL_FLAGS        0x80067148u  /* orbs won; 0x8003A0D8 gives those not handed over yet */
#define W_LEVEL_FLAGS_GIVEN  0x80066FF0u
#define W_PAY_TABLE          0x80064670u  /* Moneybags, see progress.c */
#define W_PAYMENTS           37           /* entries in it */

/* Terrain animations, see terrain.c */
#define W_ANIM_LISTS         0x800681D4u
#define W_ANIM_FN            0x8002365Cu
#define W_ANIM_FRAME         0x80023710u  /* sets the frame of one */
#define W_ANIM_QUIET         30           /* ticks that a level takes to set itself up */

/* Object types */
#define W_LEVEL_PORTAL       0x40A        /* in the homeworlds */
#define W_SHOT_TYPE          0x1E3u       /* superflame shot, spawned by 0x80030758 */
#define W_GLIMMER_ROCK       0x23Du
#define W_GLIMMER_MOLE       0x242u

/* ---- limits and rhythm of the sync ---- */

#define W_MAX_MOBYS          512
#define W_AI_MAX             256          /* bytes of AI block sent at most */
#define W_SYNC_DIST          16000        /* we send only objects this close to us */
#define W_HIT_HOLD           120          /* frames an object follows whoever shot it */
#define W_EVERY              6            /* frames between sends (60 Hz / 6 = 10 Hz) */
#define W_SUMMARY            120          /* frames between level summaries (2 s) */
#define W_PROGRESS           60           /* frames between progress messages (1 s) */
#define W_BITS_EVERY         120

/* ---- messages with a fixed size ---- */

#define W_LEVELS             32
#define W_GEM_BYTES          32
#define W_GEM_KEYS           (8 * W_GEM_BYTES)
#define W_NO_COLOUR          UINT8_MAX
#define W_SHOT_LEN           32
#define W_SHOT_HEAD          24           /* bytes before the AI words of a shot */
#define W_SHOT_AI            (W_SHOT_LEN - W_SHOT_HEAD)
#define W_BUBBLE_LEN         44
#define W_SHOT_MAX           W_BUBBLE_LEN /* the longest one */
#define W_LEVEL_EVENT_BYTES  8
#define W_DROP_LEN           (8 + W_GEM_BYTES)
#define W_PROGRESS_LEN       (4 + 4 * W_LEVELS + 2 * W_LEVELS + 2 * 37) /* + Moneybags flags (W_PAYMENTS) */
#define W_BITS_LEN           (4 + W_LEVELS + W_GEM_BYTES * W_LEVELS)
#define W_GLIMMER_MSG        'Q'

/* Glimmer's first Zoe, whose checkpoint continues the tutorial. */
#define W_GLIMMER_TUTORIAL_ZOE 27

/* ---- state ---- */

/* An object held by whoever hit it with a superflame shot. */
typedef struct {
    unsigned until, sent;       /* frame it ends, and the one we last told the others */
    uint8_t slot, turn, news;   /* who holds it; the higher turn hit it later */
} HitHold;

/* A player in our level, and where. */
typedef struct { int32_t x, y, z; int slot; } Player;

enum { PORTAL_BYTES = 0x44, PORTALS = 16, PORTAL_LEN = 8 + PORTALS };

/* See level.h. */
typedef struct Tick Tick;
typedef struct Frame Frame;
typedef struct Packet Packet;
typedef struct Snapshot Snapshot;
typedef struct LevelModule LevelModule;

/* This tick */
extern openpete_mod_t* g_self;
extern CPUState* g_cpu;                    /* this tick's, for game calls */
extern unsigned g_frame;

/* The level (world.c, objects.c) */
extern uint32_t g_base;           /* moby array of the current level, 0 = none */
extern uint16_t g_level;
extern int g_count;
extern int g_setup;                       /* g_count .. g_setup: spawned at level setup */
extern uint16_t g_setup_type[W_MAX_MOBYS];

/* Each object */
extern uint16_t g_ai_len[W_MAX_MOBYS];
extern uint32_t g_ai_ptr[W_MAX_MOBYS];   /* its AI block when the level was set up */
extern uint8_t g_local_actor[W_MAX_MOBYS];
extern unsigned g_applied_at[W_MAX_MOBYS];   /* g_frame of the last update applied from another player */
extern uint8_t g_desp_done[W_MAX_MOBYS];  /* despawned here or told; announced */
extern uint8_t g_gem_done[W_MAX_MOBYS];   /* gem picked up here or announced */
extern uint8_t g_gem_colour[W_GEM_KEYS]; /* fixed loose gems and gem-bearing containers */
extern HitHold g_hit[W_MAX_MOBYS];

/* Ours or not */
extern int g_anim_remote;          /* our own call for a received 'A' */

/* Counters for the test log and the debug server */
extern FILE* g_test_log;
extern unsigned g_stat_sent, g_stat_recv, g_stat_applied, g_gone_sent, g_gone_recv, g_gone_applied;
extern uint16_t g_sent_n[W_MAX_MOBYS], g_applied_n[W_MAX_MOBYS], g_kept_n[W_MAX_MOBYS];
extern unsigned g_snap_n, g_snap_big;
extern uint64_t g_snap_sum;
extern int64_t g_snap_max;
extern unsigned g_sum_sent, g_sum_recv, g_sum_gems;
extern unsigned g_desp_sent, g_desp_applied;
extern unsigned g_gems_sent, g_gems_recv;
extern unsigned g_dyn_sent, g_dyn_recv;
extern unsigned g_drop_spawned;
extern unsigned g_prog_sent, g_prog_recv, g_prog_merged;
extern unsigned g_pay_merged;
extern unsigned g_bits_sent, g_bits_recv, g_bits_merged;
extern unsigned g_anim_sent, g_anim_recv;
extern unsigned g_shot_sent, g_shot_recv;

/* Sunny Beach's plates, for the same log */
extern int g_plate_n;
extern uint8_t g_plate_permanent, g_plate_latched;
extern uint8_t g_plate_sent;

/* ---- guest memory ---- */

static inline int32_t rd(uint32_t a) { return (int32_t)psx_mod_read_word(a); }

static inline int in_ram(uint32_t p) { return p >= 0x80000000u && p < 0x80200000u; }

static inline uint16_t rd16(uint32_t a) { return (uint16_t)(psx_mod_read_word(a & ~3u) >> (8 * (a & 2))); }

static inline void wr16(uint32_t a, uint16_t v) {
    const uint32_t w = psx_mod_read_word(a & ~3u), sh = 8 * (a & 2);
    psx_mod_write_word(a & ~3u, (w & ~(0xFFFFu << sh)) | ((uint32_t)v << sh));
}

static inline uint32_t moby_type(uint32_t moby) { return psx_mod_read_word(moby + 0x34) >> 16; }   /* u16 at +0x36 */

/* +0x48 of a moby that is no longer there: 0xFD (fixed array), 0xFE (a
 * spawned one, after Despawn), 0xFF (the end marker). */
static inline int gone_byte(uint32_t m) { return psx_mod_read_byte(m + 0x48) >= 0xFDu; }

static inline int despawned(uint32_t m) { return psx_mod_read_byte(m + 0x48) == W_DESPAWNED; }

static inline void put16(uint8_t* b, int* n, uint16_t v) { memcpy(b + *n, &v, 2); *n += 2; }

static inline void put32(uint8_t* b, int* n, uint32_t v) { memcpy(b + *n, &v, 4); *n += 4; }

/* Whether a message comes from our load of the level. */
static inline int same_level(const uint8_t* msg) {
    return !memcmp(msg + 2, &g_level, 2) && !memcmp(msg + 4, &g_base, 4);
}

/* ---- functions ---- */

/* commands.c */
const Player* find_player(int slot, const Player* me, const Player* others, int n);
void cheat_command(char* line, const Player* me, const Player* others, int n);
void teleport_receive(const Packet* p);
void cheats_frame(int slot);

/* debug.c */
int test_mode_log(void);
void test_log_line(const char* s);
void debug_log(void);
void debug_reset(void);
void debug_gem_tick(void);
void debug_pay_tick(void);
void debug_teleport_receive(const uint8_t* msg);

/* events.c */
void queue_rel(const uint8_t* msg10);
void send_dyn_gems(void);
int dyn_seen(int from, uint16_t serial);
void send_level_events(void);
void send_event_bits(uint8_t bits);
void events_reset(void);
void level_events_receive(const uint8_t* msg);

/* gems.c */
int gem_picked(uint32_t m);
void announce_gems(void);
void mark_collected(int i);
int count_gem(uint8_t colour, int key, int live);
void remove_gem_source(int key);
int gem_container(unsigned key);
void sync_container_gems(void);
int pick_gem(int i);
void container_gems_receive(const uint8_t* msg);
void spawned_gem_receive(const uint8_t* msg, int from);
void collectibles_load(void);
void gem_receive(const uint8_t* msg);
void collectibles_scan(int i, uint32_t m);

/* moby.c */
uint32_t hash_object(uint32_t moby, int ai_len);
void relink_bucket(uint32_t m);
void unlink_bucket(uint32_t m, int16_t b);
int despawned_i(int i);
void despawn_spawned(uint32_t m);
void moby_place(uint32_t m, const uint32_t pos[3], uint32_t turn);
void call_native(uint32_t fn, uint32_t a0, uint32_t a1, uint32_t a2);
uint32_t moby_spawn(uint32_t type, uint32_t parent);
void moby_hide(int i);
void moby_copy(uint8_t* out, uint32_t from, int len);
void moby_wear(uint32_t m, const uint8_t* body, int same);
void moby_anim(uint32_t m, uint8_t anim);
void moby_glide(uint32_t m, const int32_t pos[3], const uint8_t turn[4]);
int popcount8(unsigned v);
unsigned popcount16(unsigned mask);

/* natives.c */
int natives_init(openpete_mod_t* self);

/* objects.c */
void mark_local_links(int i, uint32_t ai, uint32_t first, uint32_t last);
int64_t dist2(const Player* p, int32_t x, int32_t y, int32_t z);
int we_own(const Player* me, const Player* others, int n, int32_t x, int32_t y, int32_t z);
void send_summary(void);
int we_own_moby(uint32_t m, const Player* me, const Player* others, int n_others);
void despawns_receive(const uint8_t* msg, int len);
void announce_despawns(void);
void despawn_local(int i);
void summary_receive(const uint8_t* msg, int len);
void send_owned(const Player* me, const Player* others, int n_others);
void snapshots_receive(const uint8_t* msg, int len, int from, const Tick* t);
int despawn_guard(uint32_t m);
void scan(uint32_t base, uint16_t level);

/* player_shots.c */
int hit_holder(int i, const Player* me, const Player* others, int n_others);
void hit_tick(int slot, int n_others);
void hit_receive(const uint8_t* msg, int len, int from);
void shot_tick(int n_others);
int shot_receive(const uint8_t* msg, int msg_len);
void player_shots_load(void);
int player_shots_init(openpete_mod_t* self);

/* portals.c */
void portal_tick(int n_others);
void portal_receive(const uint8_t* msg);

/* progress.c */
void unlock_abilities(int on);
void run_pay_live(CPUState* cpu);
void send_progress(void);
void send_bits(void);
int collect_saved_gem(int key);
void merge_bits(const uint8_t* msg);
int merge_orbs(unsigned n, uint8_t flags);
void sync_talisman_total(void);
void merge_progress(const uint8_t* msg);
void progress_reset(void);

/* registry.c */
const LevelModule* level_module(uint32_t level);

/* speedway.c */
int speedway_level(unsigned level);
unsigned speedway_victories(void);
void speedway_merge_victories(unsigned mask);
void speedway_play(const Tick* t);
int speedway_suspended(const Frame* f, int same);
void speedway_frame(const Frame* f);
int speedway_init(openpete_mod_t* self);

/* talk.c */
void talk_forget(void);
int talk_init(openpete_mod_t* self);

/* terrain.c */
void run_anim(const uint8_t* msg);
void resume_door_tracks(uint32_t id, unsigned open);
void anim_receive(const uint8_t* msg, int from);
