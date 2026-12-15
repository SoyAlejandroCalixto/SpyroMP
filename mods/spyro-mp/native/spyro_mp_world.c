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
 * tells the others, who despawn it the same way (despawn_local). A killed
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
 *   32 bytes talisman of level n (0x8006B264 + n)
 * Gems per level take the larger value and the total (0x800670CC) goes up by
 * the same amount, except for the level we are in (n = level id - 10: its
 * gems come through 'G' and 'L', merging them too would count them twice); orb flags are OR'ed and the orb total (0x8006702C) goes up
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

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define W_STATE_ADDR  0x800681C8u  /* game state, 0 = gameplay */
#define W_LEVEL_ADDR  0x80066F90u  /* current level id */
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
#define W_LEVEL_GEMS  0x8006AC04u  /* + 4n: gems of level n */
#define W_TOTAL_GEMS  0x800670CCu
#define W_LEVEL_ORBS  0x80069FD0u  /* + n: orb flags of level n */
#define W_TOTAL_ORBS  0x8006702Cu  /* byte */
#define W_TALISMANS   0x8006B264u  /* + n: 1 = talisman of level n */
#define W_PROGRESS_LEN (4 + 4 * W_LEVELS + 2 * W_LEVELS)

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
static unsigned s_frame;
static unsigned s_gems_sent, s_gems_recv;
static unsigned s_stat_sent, s_stat_recv, s_stat_applied, s_gone_sent, s_gone_recv, s_gone_applied;
static uint16_t s_sent_n[W_MAX_MOBYS], s_applied_n[W_MAX_MOBYS], s_kept_n[W_MAX_MOBYS];

static int32_t rd(uint32_t a) { return (int32_t)psx_mod_read_word(a); }

static int in_ram(uint32_t p) { return p >= 0x80000000u && p < 0x80200000u; }

static int cmp_u32(const void* a, const void* b) {
    uint32_t x = *(const uint32_t*)a, y = *(const uint32_t*)b;
    return x < y ? -1 : x > y;
}

static uint32_t moby_type(uint32_t moby);
static uint32_t hash_object(uint32_t moby, int ai_len);

/* A new level (or a reloaded one): count the mobys and size their blocks. */
static void scan(uint32_t base, uint16_t level) {
    static uint32_t ptrs[W_MAX_MOBYS];
    s_base = base;
    s_level = level;
    s_count = 0;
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
    for (int i = 0; i < s_count; ++i) {
        const uint32_t p = psx_mod_read_word(base + (uint32_t)i * W_MOBY);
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
        /* gems: only changes from here on (no first send, no resends) */
        s_sent_hash[i] = moby_type(base + (uint32_t)i * W_MOBY) == 1 ? hash_object(base + (uint32_t)i * W_MOBY, 0) : 0;
        s_sent_age[i] = 0;
        s_gem_done[i] = 0;
        s_desp_done[i] = 0;
        s_sent_n[i] = s_applied_n[i] = s_kept_n[i] = 0;
    }
}

static uint32_t moby_type(uint32_t moby) { return psx_mod_read_word(moby + 0x34) >> 16; }   /* u16 at +0x36 */

static int skipped_type(uint32_t moby) {
    const uint32_t t = moby_type(moby);
    return t == 200 || t == 0x78;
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
#define W_ARRAY_END  0x800670BCu  /* end of the level's fixed moby array */
#define W_COLLECTED  0x80067190u  /* collected bits of the level, one per moby index */
#define W_COLLECT_SUM 0x80066FB0u /* += byte +0x53 & 0x7F per collected moby */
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

/* What Despawn (0x8004132C) does to a moby of the fixed array. */
static void despawn_local(int i) {
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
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
    for (int i = 0; i < s_count && n < 64; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (s_desp_done[i] || moby_type(m) == 1 || !despawned(m)) continue;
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
#define W_LEVEL_INDEX  0x80066F54u  /* n of the current level (gems at W_LEVEL_GEMS + 4n) */
#define W_GEM_VALUES   0x80064428u  /* byte per gem colour (moby +0x49): 1, 2, 5, 10, 25 */
#define W_TOTAL_GEMS   0x800670CCu
#define W_GEMS_PICKED  0x800670B0u  /* count; colour ring at W_GEM_RING + (count & 31) */
#define W_GEM_RING     0x80078218u
#define W_LEVEL_TARGET 0x800647F4u  /* byte per level: all its gems = 100 * this */
#define W_ORB_TARGET   0x800648D4u  /* byte per level: its orb flags when all are found */
#define W_ALL_GEMS_MSG 0x800676B8u  /* 0x78 = "all gems" message */
#define W_GEM_BITS     0x8006AC84u  /* + 32n: level n's collected gems, bit per moby index */

/* MarkCollected (0x8004C3D4) */
static void mark_collected(int i) {
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
    const uint32_t word = W_COLLECTED + 4u * (uint32_t)(i >> 5);
    const uint32_t bit = 1u << (i & 31);
    if (psx_mod_read_word(word) & bit) return;
    psx_mod_write_word(word, psx_mod_read_word(word) | bit);
    psx_mod_write_word(W_COLLECT_SUM, psx_mod_read_word(W_COLLECT_SUM) + (psx_mod_read_byte(m + 0x53) & 0x7Fu));
}

/* Another player picked up gem i: count it here the way the game's AddGem
 * (0x80039678) does and remove the gem, without the pickup itself (moving the
 * gem onto our Spyro made the game float its value over OUR Spyro). Left out
 * of AddGem: the value number (0x80038F90). */
static void pick_gem(int i) {
    const uint32_t m = s_base + (uint32_t)i * W_MOBY;
    s_gem_done[i] = 1;
    const uint32_t n = psx_mod_read_word(W_LEVEL_INDEX);
    if (n >= W_LEVELS) return;
    const uint32_t value = psx_mod_read_byte(W_GEM_VALUES + psx_mod_read_byte(m + 0x49));
    const uint32_t lg = W_LEVEL_GEMS + 4u * n;
    psx_mod_write_word(lg, psx_mod_read_word(lg) + value);
    psx_mod_write_word(W_TOTAL_GEMS, psx_mod_read_word(W_TOTAL_GEMS) + value);
    const uint32_t picked = psx_mod_read_word(W_GEMS_PICKED);
    psx_mod_write_byte(W_GEM_RING + (picked & 31u), psx_mod_read_byte(m + 0x49));
    psx_mod_write_word(W_GEMS_PICKED, picked + 1);
    if (psx_mod_read_word(lg) == 100u * psx_mod_read_byte(W_LEVEL_TARGET + n) &&
        (psx_mod_read_byte(W_LEVEL_ORBS + n) != psx_mod_read_byte(W_ORB_TARGET + n) ||
         psx_mod_read_byte(W_TALISMANS + n) == 0))
        psx_mod_write_word(W_ALL_GEMS_MSG, 0x78);
    /* A gem from a container counts as the container (+0x3A: its index). */
    const uint8_t owner = psx_mod_read_byte(m + 0x3A);
    const int k = owner != 0xFF ? owner : i;
    mark_collected(k);
    const uint32_t bits = W_GEM_BITS + 32u * n + 4u * (uint32_t)(k >> 5);
    psx_mod_write_word(bits, psx_mod_read_word(bits) | (1u << (k & 31)));
    /* What Despawn (0x8004132C) does; a free gem is in no bucket (+0x34 < 0). */
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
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
        if (moby_type(m) == 1 && (s_gem_done[i] || gem_picked(m))) msg[10 + (i >> 3)] |= (uint8_t)(1u << (i & 7));
        else if (moby_type(m) != 1 && despawned(m)) msg[10 + bytes + (i >> 3)] |= (uint8_t)(1u << (i & 7));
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
    if (spyro_mp_net_send_msg(msg, sizeof(msg))) ++s_prog_sent;
}

static int popcount8(unsigned v) { int c = 0; for (; v; v &= v - 1) ++c; return c; }

static void merge_progress(const uint8_t* msg) {
    ++s_prog_recv;
    for (int n = 0; n < W_LEVELS; ++n) {
        uint32_t theirs; memcpy(&theirs, msg + 4 + 4 * n, 4);
        const uint32_t a = W_LEVEL_GEMS + 4u * (uint32_t)n;
        const uint32_t mine = psx_mod_read_word(a);
        if (n != (int)s_level - 10 && theirs > mine && theirs <= 1000) {   /* not our level (see above); 400 gems at most */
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
}

static void send_owned(const Player* me, const Player* others, int n_others) {
    static uint8_t msg[SPYRO_MP_MSG_MAX];
    int len = 0, count = 0;
    for (int i = 0; i < s_count; ++i) {
        const uint32_t m = s_base + (uint32_t)i * W_MOBY;
        if (skipped_type(m) || moby_type(m) == 1 || despawned(m)) continue;
        const uint32_t p = psx_mod_read_word(m);
        const int gone = !in_ram(p);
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

static void apply(const uint8_t* msg, int len, const Player* me, const Player* others, int n_others) {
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
            if (((gems[i >> 3] >> (i & 7)) & 1) && !s_gem_done[i] && moby_type(m) == 1 && !gem_picked(m)) {
                pick_gem(i);
                ++s_sum_gems;
            }
            if (((desp[i >> 3] >> (i & 7)) & 1) && moby_type(m) != 1) despawn_local(i);
        }
        return;
    }
    if (len == W_PROGRESS_LEN && msg[0] == 'P') { merge_progress(msg); return; }
    if (len >= 8 && msg[0] == 'D') {
        uint16_t level; uint32_t base;
        memcpy(&level, msg + 2, 2); memcpy(&base, msg + 4, 4);
        if (level != s_level || base != s_base || len < 8 + 2 * msg[1]) return;
        for (int k = 0; k < msg[1]; ++k) {
            uint16_t idx; memcpy(&idx, msg + 8 + 2 * k, 2);
            if (idx < s_count && moby_type(s_base + (uint32_t)idx * W_MOBY) != 1) despawn_local(idx);
        }
        return;
    }
    if (len == 10 && msg[0] == 'G') {
        uint16_t level, idx; uint32_t base;
        memcpy(&level, msg + 2, 2); memcpy(&base, msg + 4, 4); memcpy(&idx, msg + 8, 2);
        if (level != s_level || base != s_base || idx >= s_count || s_gem_done[idx]) return;
        const uint32_t m = s_base + (uint32_t)idx * W_MOBY;
        if (moby_type(m) != 1 || gem_picked(m)) return;
        pick_gem(idx);
        ++s_gems_recv;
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
        if (idx >= s_count) continue;
        const uint32_t m = s_base + (uint32_t)idx * W_MOBY;
        if (despawned(m) || src[0x48] == W_DESPAWNED) continue;   /* 'D' does those */
        const uint32_t p = psx_mod_read_word(m);
        /* Back from gone: the sender's AI block is at the same address. */
        const uint32_t sp = gone ? 0 : (uint32_t)(src[0] | src[1] << 8 | src[2] << 16 | (uint32_t)src[3] << 24);
        if (!gone && (!in_ram(sp) || ai != s_ai_len[idx])) continue;
        /* Its data only where OUR moby has it (or had it at level setup,
         * when it is gone here): an AI block written anywhere else lands on
         * someone else's data. */
        if (!gone && ai && sp != p && (in_ram(p) || sp != s_ai_ptr[idx])) continue;
        /* The sender thought it was the closest; if we see ourselves closer,
         * we keep ours (and send it). */
        if (we_own(me, others, n_others, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14))) { ++s_kept_n[idx]; continue; }
        ++s_applied_n[idx];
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
            uint32_t w; memcpy(&w, src + off, 4);
            psx_mod_write_word(m + off, w);
        }
        if (!gone)
            for (int off = 0; off < ai; off += 4) {
                uint32_t w; memcpy(&w, src + W_MOBY + off, 4);
                psx_mod_write_word(sp + (uint32_t)off, w);
            }
        s_sent_hash[idx] = hash_object(m, gone ? 0 : ai);   /* not ours to resend as changed */
        ++s_stat_applied;
    }
}

static void debug_log(void);
static volatile int s_test_gem;

static void world_vblank(void) {
    static uint8_t buf[SPYRO_MP_MSG_MAX];
    ++s_frame;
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
    int from;
    if (my_slot < 0 || state != 0 || !level || !in_ram(base)) {
        s_base = 0;
        while (spyro_mp_net_recv_msg(buf, sizeof(buf), &from) > 0) {}
        return;
    }
    if (base != s_base || level != s_level) scan(base, level);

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

    int len;
    while ((len = spyro_mp_net_recv_msg(buf, sizeof(buf), &from)) > 0) {
        ++s_stat_recv;
        apply(buf, len, &me, others, n_others);
    }
    if (n_others) { announce_gems(); announce_despawns(); }
    if (n > 0 && s_frame % W_PROGRESS == 0) send_progress();
    if (n_others && s_frame % W_SUMMARY == 0) send_summary();
    if (n_others && s_frame % W_EVERY == 0) send_owned(&me, others, n_others);
}

static void debug_log(void) {
    static FILE* f;
    static int tried, watch[8], n_watch;
    if (!tried) {
        tried = 1;
        const char* path = getenv("SPYRO_MP_WORLD_LOG");
        if (path && *path) f = fopen(path, "w");
        const char* w = getenv("SPYRO_MP_WORLD_WATCH");
        while (w && *w && n_watch < 8) {
            watch[n_watch++] = atoi(w);
            w = strchr(w, ',');
            if (w) ++w;
        }
    }
    if (!f || s_frame % 60) return;
    fprintf(f, "gems=%d/%d/%d s%u r%u ", rd(0x800670CCu), rd(0x80067660u), rd(0x8006AC08u), s_gems_sent, s_gems_recv);
    fprintf(f, "collected=%d bits=%08x ", rd(W_COLLECT_SUM), psx_mod_read_word(W_COLLECTED));
    fprintf(f, "snap n%u big%u rms%.0f max%.0f ", s_snap_n, s_snap_big, s_snap_n ? sqrt((double)s_snap_sum / s_snap_n) : 0.0, sqrt((double)s_snap_max));
    fprintf(f, "prog idol=%d orbs2=%02x tal2=%u total gems=%d orbs=%u r%u m%u ", rd(W_LEVEL_GEMS + 8), psx_mod_read_byte(W_LEVEL_ORBS + 2),
            psx_mod_read_byte(W_TALISMANS + 2), rd(W_TOTAL_GEMS), psx_mod_read_byte(W_TOTAL_ORBS), s_prog_recv, s_prog_merged);
    fprintf(f, "sum s%u r%u g%u desp s%u a%u ", s_sum_sent, s_sum_recv, s_sum_gems, s_desp_sent, s_desp_applied);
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
    int n = snprintf(reply, (size_t)cap, "level=%u base=%08x mobys=%d sent=%u msgs recv=%u objects applied=%u gone s/r/a=%u/%u/%u summary s/r=%u/%u gems=%u despawn s/a=%u/%u progress s/r/merged=%u/%u/%u",
                     s_level, s_base, s_count, s_stat_sent, s_stat_recv, s_stat_applied, s_gone_sent, s_gone_recv, s_gone_applied,
                     s_sum_sent, s_sum_recv, s_sum_gems, s_desp_sent, s_desp_applied,
                     s_prog_sent, s_prog_recv, s_prog_merged);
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

/* Called by spyro_mp.c: once a tick, and for a debug command. */
void spyro_mp_world_tick(void) { world_vblank(); }
int spyro_mp_world_command(const char* args, char* reply, int cap) { return world_command(args, reply, cap); }
