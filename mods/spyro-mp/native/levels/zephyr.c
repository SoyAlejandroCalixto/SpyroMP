/* Zephyr. Its NPCs count, zap and move the camera for the local Spyro, so each
 * client runs its own. This message carries what they share: cowleks in the
 * pen and plants grown. The seven seeds of the
 * level travel in another one: there is one of each for the whole room. */
#include "../world/level.h"

enum { ZP_PEEP = 28, ZP_ROMEO = 47, ZP_JULIET = 48, ZP_PROF = 53, ZP_PROF_FIRST = 55, ZP_SOLDIER = 56,
       ZP_MUNITIONS = 38, ZP_EFFECT = 131, ZP_TARGET = 206 };
enum { ZP_COWS = 7, ZP_PLANTS = 8, ZP_BLAST_ANIM = 8 };
enum { ZP_FIVE = 1, ZP_SEVEN = 2, ZP_LOVERS = 4, ZP_PLANTED = 8 }; /* orb bits */
#define W_ZEPHYR_ORBS  (W_LEVEL_ORBS + 13)
#define W_ZEPHYR_FLAGS 0x80067148u /* the same bits: objective done */
#define W_ZEPHYR_COWS  0x80066FECu /* cowleks penned; Bo Peep rewards 5 and 7 */
#define W_ZEPHYR_BLAST 0x800671C0u /* the munitions scene has been played */
#define W_TERRAIN_ANIMS 0x800673E8u /* list, animation n at n + 1; +4 is its damage */

typedef struct {
    uint8_t tag, level;
    uint8_t cows[ZP_COWS];     /* changes of each cowlek; odd: in the pen */
    uint8_t plants[ZP_PLANTS]; /* the same for each plant; odd: grown */
    uint8_t spare;
    uint8_t winner;            /* player who moved the last cowlek */
    uint16_t rank;             /* cowlek changes when they did */
} ZephyrRoom;

enum { ZP_FIXED_SEEDS = 4, ZP_SEEDS = 7, ZP_FIRST_SEED = 49 }; /* then one from 55 and two from 53 */
enum { SEED_NONE, SEED_FREE, SEED_HELD, SEED_MOVING, SEED_PLANTED };
#define ZP_SEED_TYPE   0x12Bu
#define ZP_SEED_SHOWN  6u          /* a state the native update ignores: moved from here */

typedef struct {
    uint8_t seq, state;        /* seq: changes so far; the higher one is right */
    uint8_t who;               /* player who made the last one, and who holds or spat it */
    uint8_t plant;             /* where it is planted */
    int32_t pos[3], home[3];   /* home: where it goes back when its player leaves */
} ZephyrSeed;

typedef struct {
    uint8_t tag, level, spare[2];
    ZephyrSeed seed[ZP_SEEDS];
} ZephyrSeeds;

static struct {
    ZephyrSeeds seeds;
    uint32_t seed_moby[ZP_SEEDS]; /* the local one, 0 if there is none */
    uint8_t seed_away[ZP_SEEDS];  /* frames its player has been missing */
    uint8_t start_over, seeds_dirty;
    ZephyrRoom room;
    uint32_t base, tick;       /* load the actor state below belongs to */
    uint8_t cow[ZP_COWS], plant[ZP_PLANTS]; /* as seen in the last frame */
    uint8_t late[ZP_COWS];     /* frames a cowlek has disagreed with the room */
    int32_t count;             /* cowleks last written for the native update */
    unsigned full;             /* frame in which a reward became due */
    uint8_t loaded, reload, orbs, blast, target, dirty;
} zephyr;

static const uint8_t zephyr_cows[ZP_COWS] = {27, 29, 30, 31, 32, 128, 129};
#define ZP_FIRST_PLANT 39

static uint32_t zephyr_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static int zephyr_active(void) {
    return g_base && g_level == W_ZEPHYR && g_count > ZP_TARGET &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_ZEPHYR && spyro_mp_net_my_slot() >= 0;
}

static int zephyr_local(int i, uint32_t type) {
    if (type == ZP_SEED_TYPE || type == 0x12E) return 1; /* 0x12E: plants */
    return i == ZP_PEEP || i == ZP_ROMEO || i == ZP_JULIET || i == ZP_PROF || i == ZP_PROF_FIRST || i == ZP_SOLDIER;
}

static void zephyr_send(void) {
    zephyr.room.tag = 'V';
    zephyr.room.level = W_ZEPHYR;
    if (spyro_mp_net_send_msg(&zephyr.room, sizeof zephyr.room)) zephyr.dirty = 0;
}

static void zephyr_merge(uint8_t* mine, const uint8_t* theirs, int n) {
    for (int k = 0; k < n; ++k) {
        const uint8_t more = (uint8_t)(theirs[k] - mine[k]);
        if (more && more < 128) mine[k] = theirs[k];
    }
}

static void zephyr_receive(const uint8_t* msg) {
    ZephyrRoom in;
    memcpy(&in, msg, sizeof in);
    if (in.winner >= SPYRO_MP_MAX_PLAYERS) return;
    zephyr_merge(zephyr.room.cows, in.cows, ZP_COWS);
    zephyr_merge(zephyr.room.plants, in.plants, ZP_PLANTS);
    if (in.rank > zephyr.room.rank || (in.rank == zephyr.room.rank && in.winner < zephyr.room.winner)) {
        zephyr.room.rank = in.rank;
        zephyr.room.winner = in.winner;
    }
}

static int zephyr_penned(void) {
    int n = 0;
    for (int k = 0; k < ZP_COWS; ++k) n += zephyr.room.cows[k] & 1;
    return n;
}

static void zephyr_cow_tick(const Player* me, const Player* others, int n_others, unsigned present) {
    const int32_t moved = zephyr.loaded ? rd(W_ZEPHYR_COWS) - zephyr.count : 0;
    const unsigned slot = (unsigned)me->slot, alone = present == 1u << slot;
    for (int k = 0; k < ZP_COWS; ++k) {
        const int i = zephyr_cows[k];
        const uint32_t m = zephyr_moby(i), ai = psx_mod_read_word(m);
        if (!in_ram(ai) || gone_byte(m)) continue;
        const uint8_t in_pen = psx_mod_read_word(ai + 0x5C) != 0, wanted = zephyr.room.cows[k] & 1;
        const int changed = in_pen != zephyr.cow[k];
        zephyr.cow[k] = in_pen;
        if (in_pen == wanted) { zephyr.late[k] = 0; continue; }
        /* The native update counts what it moves, a snapshot does not. */
        const int native = changed && (in_pen ? moved > 0 : moved < 0) &&
            (alone || we_own(me, others, n_others, rd(m + 12), rd(m + 16), rd(m + 20)));
        if (native) {
            ++zephyr.room.cows[k];
            ++zephyr.room.rank;
            zephyr.room.winner = (uint8_t)slot;
            zephyr.dirty = 1;
        } else if (++zephyr.late[k] >= 30) {
            /* What a checkpoint does: +0x2C puts a penned cowlek in its place. */
            psx_mod_write_word(ai + 0x5C, wanted);
            psx_mod_write_word(ai + 0x2C, wanted);
            zephyr.cow[k] = wanted;
            zephyr.late[k] = 0;
        }
    }
    /* One player takes the zap and the orb: the last to move a cowlek or, if
     * they have left, the lowest slot. Everyone else stays one short. */
    const int total = zephyr_penned();
    const int due = !(zephyr.orbs & ZP_FIVE) ? (total >= 5 ? 4 : 0) : !(zephyr.orbs & ZP_SEVEN) && total == 7 ? 6 : 0;
    if (!due) zephyr.full = 0;
    else if (!zephyr.full) zephyr.full = g_frame;
    unsigned winner = zephyr.room.winner;
    if (!(present & (1u << winner))) for (winner = 0; !(present & (1u << winner)); ++winner) {}
    zephyr.count = due && (winner != slot || g_frame - zephyr.full < (alone ? 2u : 20u)) ? due : total;
    /* Only cowlek 27 updates before Bo Peep. Do not let it reach the reward
     * and be seen by her in the same frame. */
    if (!alone && !due && total == (zephyr.orbs & ZP_FIVE ? 6 : 4) && !(zephyr.orbs & ZP_SEVEN) &&
        !(zephyr.room.cows[0] & 1)) --zephyr.count;
    psx_mod_write_word(W_ZEPHYR_COWS, (uint32_t)zephyr.count);
}

/* The native states do the rest: 1 plays the growth, and a flame on the
 * terrain of a grown plant takes it back and returns its seed. */
static void zephyr_plant_tick(void) {
    const uint32_t list = psx_mod_read_word(W_TERRAIN_ANIMS);
    for (int k = 0; k < ZP_PLANTS; ++k) {
        const uint32_t m = zephyr_moby(ZP_FIRST_PLANT + k), ai = psx_mod_read_word(m);
        const uint8_t state = psx_mod_read_byte(m + 0x48), grown = state >= 1 && state <= 3;
        if (moby_type(m) != 0x12E || state > 4 || !in_ram(ai) || !in_ram(list)) continue;
        if (grown != (zephyr.room.plants[k] & 1)) {
            if (zephyr.loaded && grown != zephyr.plant[k]) {
                ++zephyr.room.plants[k];
                zephyr.dirty = 1;
            } else if (state == 0) {
                psx_mod_write_byte(m + 0x48, 1);
            } else if (state == 3) {
                const uint32_t terrain = psx_mod_read_word(list + 4u * psx_mod_read_word(ai) + 4u);
                if (in_ram(terrain)) psx_mod_write_word(terrain + 4, psx_mod_read_word(terrain + 4) | 0x10000u);
            }
        }
        const uint8_t now = psx_mod_read_byte(m + 0x48);
        zephyr.plant[k] = now >= 1 && now <= 3;
    }
}

static void zephyr_seeds_send(void) {
    zephyr.seeds.tag = 'V';
    zephyr.seeds.level = W_ZEPHYR;
    if (spyro_mp_net_send_msg(&zephyr.seeds, sizeof zephyr.seeds)) zephyr.seeds_dirty = 0;
}

static void zephyr_seeds_receive(const uint8_t* msg) {
    ZephyrSeeds in;
    memcpy(&in, msg, sizeof in);
    for (int k = 0; k < ZP_SEEDS; ++k) {
        const ZephyrSeed* a = &in.seed[k];
        ZephyrSeed* b = &zephyr.seeds.seed[k];
        if (a->state > SEED_PLANTED || a->who >= SPYRO_MP_MAX_PLAYERS || a->plant >= ZP_PLANTS) continue;
        const uint8_t more = (uint8_t)(a->seq - b->seq);
        /* Two players at the same time: the lower slot. The same player with
         * the same change only moves it. */
        if ((more && more < 128) || (!more && a->seq && (a->who < b->who ||
            (a->who == b->who && a->who != spyro_mp_net_my_slot())))) *b = *a;
    }
}

static void zephyr_seed_set(int k, uint8_t state) {
    ZephyrSeed* e = &zephyr.seeds.seed[k];
    ++e->seq;
    e->state = state;
    e->who = (uint8_t)spyro_mp_net_my_slot();
    zephyr.seeds_dirty = 1;
}

static void zephyr_seed_home(int k) {
    ZephyrSeed* e = &zephyr.seeds.seed[k];
    memcpy(e->pos, e->home, sizeof e->pos);
    zephyr_seed_set(k, SEED_FREE);
}

static void zephyr_seed_place(uint32_t m, const int32_t to[3]) {
    uint32_t pos[3];
    memcpy(pos, to, sizeof pos);
    moby_place(m, pos, psx_mod_read_word(m + 0x44));
}

static void zephyr_seed_show(uint32_t m, uint8_t state) {
    if (psx_mod_read_byte(m + 0x48) == 1) { /* as in the native state 2, after a mouth */
        psx_mod_write_byte(m + 0x4F, 0x20);
        psx_mod_write_byte(m + 0x4C, 0x50);
        psx_mod_write_byte(m + 0x4D, 1);
    }
    psx_mod_write_byte(m + 0x48, state);
}

/* Someone else has it: open the local Spyro's mouth. */
static void zephyr_seed_release(uint32_t m) {
    if (psx_mod_read_word(W_HELD_MOBY) == m) {
        psx_mod_write_word(W_HELD_MOBY, 0);
        psx_mod_write_word(W_MOUTH_STATE, 0);
        psx_mod_write_word(W_MOUTH_TIMER, 0);
    }
    if (psx_mod_read_word(W_SPYRO_ADDR + 0x218) == m) { /* touched in this update */
        psx_mod_write_word(W_SPYRO_ADDR + 0x218, 0);
        psx_mod_write_word(W_SPYRO_ADDR + 0x20C, psx_mod_read_word(W_SPYRO_ADDR + 0x20C) & ~0x10000001u);
    }
}

static void zephyr_seed_remove(uint32_t m) {
    zephyr_seed_release(m);
    if (m >= g_base + (uint32_t)g_count * W_MOBY) { despawn_spawned(m); return; }
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
}

static int zephyr_seed_alive(uint32_t m) {
    return m && in_ram(m) && moby_type(m) == ZP_SEED_TYPE && !gone_byte(m) && in_ram(psx_mod_read_word(m));
}

static uint32_t zephyr_seed_spawn(void) {
    const uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR), slot = psx_mod_read_word(W_SPAWN_NEXT);
    const uint32_t limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!g_cpu || !in_ram(fn) || !in_ram(slot) || !in_ram(limit) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return 0;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = ZP_SEED_TYPE;
    g_cpu->a1 = zephyr_moby(ZP_FIRST_PLANT);
    g_mp_api->call(g_cpu, fn);
    const uint32_t m = g_cpu->v0;
    *g_cpu = saved;
    return zephyr_seed_alive(m) ? m : 0;
}

static int zephyr_near(uint32_t a, uint32_t b, int64_t reach) {
    const int64_t dx = rd(a + 12) - rd(b + 12), dy = rd(a + 16) - rd(b + 16);
    return dx * dx + dy * dy < reach * reach;
}

/* A seed the native scripts have just made: a plant returns the one planted
 * there, and a professor gives his. Any other would be one too many. */
static void zephyr_seed_adopt(uint32_t m) {
    for (int p = 0; p < ZP_PLANTS; ++p) {
        if (!zephyr_near(m, zephyr_moby(ZP_FIRST_PLANT + p), 1200)) continue;
        /* Odd: planted again while ours was still going down. */
        for (int k = 0; k < ZP_SEEDS && !(zephyr.room.plants[p] & 1); ++k) {
            ZephyrSeed* e = &zephyr.seeds.seed[k];
            if (e->state != SEED_PLANTED || e->plant != p) continue;
            zephyr.seed_moby[k] = m;
            zephyr_seed_set(k, SEED_MOVING);
            return;
        }
        zephyr_seed_remove(m);
        return;
    }
    const int first = zephyr_near(m, zephyr_moby(ZP_PROF_FIRST), 3000);
    if (first || zephyr_near(m, zephyr_moby(ZP_PROF), 3000))
        for (int k = first ? 4 : 5; k < (first ? 5 : ZP_SEEDS); ++k)
            if (zephyr.seeds.seed[k].state == SEED_NONE) {
                zephyr.seed_moby[k] = m;
                zephyr_seed_set(k, SEED_MOVING);
                return;
            }
    zephyr_seed_remove(m);
}

static void zephyr_seed_find(void) {
    for (int i = g_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = zephyr_moby(i);
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) return;
        if (!zephyr_seed_alive(m)) continue;
        int k = 0;
        while (k < ZP_SEEDS && zephyr.seed_moby[k] != m) ++k;
        if (k == ZP_SEEDS) zephyr_seed_adopt(m);
    }
}

/* The local moby is the seed while we hold or spit it, or it lies free. */
static void zephyr_seed_own(int k, uint32_t m) {
    ZephyrSeed* e = &zephyr.seeds.seed[k];
    if (!m) { zephyr_seed_home(k); return; } /* fell out of the level */
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    const uint32_t target = psx_mod_read_word(psx_mod_read_word(m) + 0x10);
    if (state == 1) {
        if (e->state != SEED_HELD) zephyr_seed_set(k, SEED_HELD);
        return;
    }
    for (int c = 0; c < 3; ++c) e->pos[c] = rd(m + 12 + 4 * (uint32_t)c);
    if (state == 0x63) {
        const uint32_t first = zephyr_moby(ZP_FIRST_PLANT);
        if (target < first || target >= first + ZP_PLANTS * W_MOBY) return;
        e->plant = (uint8_t)((target - first) / W_MOBY);
        zephyr_seed_set(k, SEED_PLANTED);
    } else if (state) {
        if (e->state != SEED_MOVING) zephyr_seed_set(k, SEED_MOVING);
        else if (g_frame % 2 == 0) zephyr.seeds_dirty = 1;
    } else {
        if (!e->home[2]) memcpy(e->home, e->pos, sizeof e->home); /* a present, where it first lay */
        zephyr_seed_set(k, SEED_FREE);
    }
}

static void zephyr_seed_tick(unsigned present) {
    const unsigned slot = (unsigned)spyro_mp_net_my_slot(), alone = present == 1u << slot;
    if (!zephyr.loaded) {
        if (alone) memset(&zephyr.seeds, 0, sizeof zephyr.seeds);
        memset(zephyr.seed_moby, 0, sizeof zephyr.seed_moby);
        for (int k = 0; k < ZP_SEEDS; ++k) {
            ZephyrSeed* e = &zephyr.seeds.seed[k];
            if (k < ZP_FIXED_SEEDS) {
                const uint32_t m = zephyr_moby(ZP_FIRST_SEED + k);
                if (zephyr_seed_alive(m)) zephyr.seed_moby[k] = m;
                for (int c = 0; c < 3; ++c) e->home[c] = rd(m + 12 + 4 * (uint32_t)c);
                if (!e->seq) { e->state = SEED_FREE; memcpy(e->pos, e->home, sizeof e->pos); }
            }
            const int out = e->state == SEED_HELD || e->state == SEED_MOVING, mine = out && e->who == slot;
            /* "Start over" brings back every seed that is not planted. The
             * professor then gives his own again. */
            if (zephyr.start_over && !alone && e->state != SEED_PLANTED && (!out || mine)) {
                if (k < ZP_FIXED_SEEDS) zephyr_seed_home(k);
                else if (e->state) { memset(e->home, 0, sizeof e->home); zephyr_seed_set(k, SEED_NONE); }
            } else if (mine) zephyr_seed_home(k);
        }
        zephyr.start_over = 0;
    }
    zephyr_seed_find();
    for (int k = 0; k < ZP_SEEDS; ++k) {
        ZephyrSeed* e = &zephyr.seeds.seed[k];
        uint32_t m = zephyr.seed_moby[k];
        if (!zephyr_seed_alive(m)) m = zephyr.seed_moby[k] = 0;
        const int out = e->state == SEED_HELD || e->state == SEED_MOVING;
        if (out && e->who == slot) { zephyr_seed_own(k, m); continue; }
        if (!out || (present & (1u << e->who))) zephyr.seed_away[k] = 0;
        else if (++zephyr.seed_away[k] >= 60 && !(present & ((1u << slot) - 1u))) {
            zephyr.seed_away[k] = 0;
            zephyr_seed_home(k);
        }
        if (e->state == SEED_FREE || e->state == SEED_MOVING) {
            if (!m) {
                m = zephyr.seed_moby[k] = zephyr_seed_spawn();
                if (!m) continue;
                zephyr_seed_show(m, 0);
                zephyr_seed_place(m, e->pos);
            }
            const uint8_t state = psx_mod_read_byte(m + 0x48);
            if (e->state == SEED_FREE) {
                if ((state == 1 && psx_mod_read_word(W_HELD_MOBY) == m) || (state >= 2 && state <= 5)) {
                    zephyr_seed_own(k, m); /* picked up or pushed here */
                    continue;
                }
                const int64_t dx = rd(m + 12) - e->pos[0], dy = rd(m + 16) - e->pos[1], dz = rd(m + 20) - e->pos[2];
                if (state) zephyr_seed_show(m, 0);
                if (state || dx * dx + dy * dy > 64 * 64 || dz * dz > 512 * 512) zephyr_seed_place(m, e->pos);
            } else {
                zephyr_seed_release(m);
                const int hidden = state == 1;
                if (state != ZP_SEED_SHOWN) zephyr_seed_show(m, ZP_SEED_SHOWN);
                int32_t to[3];
                for (int c = 0; c < 3; ++c) {
                    const int32_t at = rd(m + 12 + 4 * (uint32_t)c);
                    to[c] = hidden ? e->pos[c] : at + (e->pos[c] - at) / 2;
                }
                zephyr_seed_place(m, to);
            }
        } else if (m && e->state == SEED_HELD) {
            zephyr_seed_release(m);
            psx_mod_write_byte(m + 0x48, 1); /* hidden, as in a mouth */
        } else if (m && psx_mod_read_byte(m + 0x48) != 0x63) { /* that one is planting itself */
            zephyr_seed_remove(m);
            zephyr.seed_moby[k] = 0;
        }
    }
    /* A professor whose seeds are out has given them, whoever asked. */
    for (int k = 4; k < 6; ++k) {
        const uint32_t ai = psx_mod_read_word(zephyr_moby(k == 4 ? ZP_PROF_FIRST : ZP_PROF));
        if (zephyr.seeds.seed[k].state == SEED_NONE || !in_ram(ai) || psx_mod_read_byte(ai + 2)) continue;
        psx_mod_write_byte(ai + 2, 1);
        psx_mod_write_byte(ai + 5, 0);
    }
}

/* The level is being loaded again. AI +4 is the answer to a professor's
 * question, and 2 is "start over" (0x8007EFB4). */
static void zephyr_reload(void) {
    if (!zephyr.reload && g_base && zephyr.base == g_base)
        for (int k = 0; k < 2; ++k) {
            const uint32_t ai = psx_mod_read_word(zephyr_moby(k ? ZP_PROF : ZP_PROF_FIRST));
            if (in_ram(ai) && psx_mod_read_byte(ai + 2) == 4 && psx_mod_read_byte(ai + 4) == 2) zephyr.start_over = 1;
        }
    zephyr.reload = 1;
}

/* Soldier 56 waits for the munitions building and shows it burning. When the
 * building was destroyed by someone else, do what he does at 0x80073858. */
static void zephyr_soldier_tick(void) {
    const uint32_t m = zephyr_moby(ZP_SOLDIER), ai = psx_mod_read_word(m);
    if (!gone_byte(zephyr_moby(ZP_MUNITIONS))) zephyr.blast = 1; /* seen standing in this load */
    else if (zephyr.blast != 2) {
        const int own = zephyr.blast && !g_desp_done[ZP_MUNITIONS] && g_applied_at[ZP_MUNITIONS] != g_frame;
        zephyr.blast = 2;
        if (!own && in_ram(ai) && !psx_mod_read_word(W_ZEPHYR_BLAST) && rd(ai + 0x24) >= 0) {
            const uint8_t start[10] = {'A', ZP_BLAST_ANIM, 0, 0, 0, 0, 0, 0, 0xFC, 0};
            run_anim(start);
            const uint32_t effect = zephyr_moby(ZP_EFFECT);
            if (!gone_byte(effect)) psx_mod_write_byte(effect + 0x48, 2);
            psx_mod_write_word(W_ZEPHYR_BLAST, 1);
            psx_mod_write_word(ai + 0x24, 0xFFFFFFFFu);
        }
    }
    /* The talisman is here already: he no longer starts talking by himself. */
    if (psx_mod_read_byte(W_TALISMANS + 13) && in_ram(ai) && psx_mod_read_byte(ai + 5) == 1)
        psx_mod_write_byte(ai + 5, 0xFF);
}

/* Another player's orb also ends the objective here. Move the NPC on to the
 * line it has after the reward. Whoever earned the orb has the flag already. */
static void zephyr_npc_tick(void) {
    static const struct { uint8_t bit, npc, line, talk; } after[4] = {
        {ZP_FIVE, ZP_PEEP, 3, 0}, {ZP_SEVEN, ZP_PEEP, 4, 0xFF}, {ZP_LOVERS, ZP_JULIET, 1, 0}, {ZP_PLANTED, ZP_PROF, 1, 0}};
    const uint8_t orbs = psx_mod_read_byte(W_ZEPHYR_ORBS) & 0xF, flags = psx_mod_read_byte(W_ZEPHYR_FLAGS);
    if ((orbs & ~zephyr.orbs) & ZP_FIVE) zephyr.full = 0; /* seven may already be in the pen */
    zephyr.orbs = orbs;
    if (!(orbs & ~flags)) return;
    psx_mod_write_byte(W_ZEPHYR_FLAGS, flags | orbs);
    for (int k = 0; k < 4; ++k) {
        const uint32_t ai = psx_mod_read_word(zephyr_moby(after[k].npc));
        if (!(orbs & ~flags & after[k].bit) || !in_ram(ai)) continue;
        psx_mod_write_byte(ai + 2, after[k].line);
        psx_mod_write_byte(ai + 5, after[k].talk);
        /* With the flag set, Juliet takes her final place. */
        if (after[k].npc == ZP_JULIET) wr16(ai + 0x3C, 1);
    }
}

static void zephyr_tick(const Player* me, const Player* others, int n_others, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    unsigned present = 1u << me->slot;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_ZEPHYR) present |= 1u << peers[i].slot;
    if (zephyr.reload || zephyr.base != g_base || tick < zephyr.tick) {
        /* A new load of the actors. What the room did stays while someone
         * else is here. Alone, the native checkpoint decides. */
        zephyr.reload = zephyr.loaded = zephyr.blast = 0;
        zephyr.full = 0;
        zephyr.base = g_base;
        memset(zephyr.late, 0, sizeof zephyr.late);
        if (present == 1u << me->slot) memset(&zephyr.room, 0, sizeof zephyr.room);
    }
    zephyr.tick = tick;
    if (tick < 5) return;
    if (!zephyr.loaded && present == 1u << me->slot) {
        for (int k = 0; k < ZP_COWS; ++k) {
            const uint32_t ai = psx_mod_read_word(zephyr_moby(zephyr_cows[k]));
            zephyr.room.cows[k] = in_ram(ai) && psx_mod_read_word(ai + 0x5C);
        }
    }
    zephyr_npc_tick();
    zephyr_cow_tick(me, others, n_others, present);
    zephyr_plant_tick();
    zephyr_seed_tick(present);
    zephyr_soldier_tick();
    zephyr.loaded = 1;
    if (n && (zephyr.dirty || g_frame % (zephyr.full && g_frame - zephyr.full < 60 ? 4 : 20) == 0)) zephyr_send();
    if (n && (zephyr.seeds_dirty || g_frame % 20 == 10)) zephyr_seeds_send();
}

/* The HUD (0x8006F7D8) prints the counter, which is held one short while
 * someone else takes the reward. Give it the cowleks in the pen. */
void spyro_mp_zephyr_hud(CPUState* cpu) {
    if (!zephyr_active() || !zephyr.loaded) {
        g_mp_api->base(cpu);
        return;
    }
    const uint32_t count = psx_mod_read_word(W_ZEPHYR_COWS);
    psx_mod_write_word(W_ZEPHYR_COWS, (uint32_t)(zephyr_penned() + (int32_t)count - zephyr.count));
    g_mp_api->base(cpu);
    psx_mod_write_word(W_ZEPHYR_COWS, count);
}

/* The balloon with a jar (type 0xD0), shot with the cannon. It falls in state
 * 1. Whoever stands closest may not know about the hit yet, so one that falls
 * is never put back, and everyone hears about it. */
static int zephyr_falling(int i) {
    const uint32_t m = zephyr_moby(i);
    return g_level == W_ZEPHYR && moby_type(m) == 0xD0 && !gone_byte(m) && psx_mod_read_byte(m + 0x48);
}

/* Eight plants and the munitions scene, started by each client's own actor. */
static int zephyr_local_anim(uint32_t id) { return id <= 8; }

static int zephyr_awarded(void) { return psx_mod_read_byte(W_ZEPHYR_ORBS) || psx_mod_read_byte(W_TALISMANS + 13); }

static void zephyr_reset(void) { memset(&zephyr, 0, sizeof zephyr); }

static void zephyr_leave(unsigned why) {
    (void)why;
    zephyr_reset();
}

static void zephyr_paused(uint32_t state) {
    (void)state;
    if (!zephyr.room.tag || g_frame % 20) return;
    zephyr_send();
    zephyr_seeds_send();
}

static int zephyr_on_receive(const Packet* p) {
    if (room_packet(p, W_ZEPHYR, sizeof(ZephyrRoom))) {
        if (zephyr_active()) zephyr_receive(p->msg);
    } else if (room_packet(p, W_ZEPHYR, sizeof(ZephyrSeeds))) {
        if (zephyr_active()) zephyr_seeds_receive(p->msg);
    } else return 0;
    return 1;
}

static void zephyr_on_tick(const Tick* t) {
    if (zephyr_active()) zephyr_tick(t->me, t->others, t->n_others, t->peers, t->n_peers);
}

static unsigned zephyr_send_rule(int i, uint32_t m, uint32_t type, int slot) {
    (void)m;
    (void)type;
    (void)slot;
    return zephyr_falling(i) ? SEND_FAR | SEND_UNOWNED | SEND_UNCHANGED : 0;
}

static int zephyr_accept(const Snapshot* s, const Tick* t) {
    (void)t;
    return zephyr_falling(s->index) ? ACCEPT_NO : ACCEPT_BY_OWNER;
}

static int zephyr_keep(const Snapshot* s, const Tick* t, int keep) {
    (void)t;
    return s->type == 0xD0 && s->src[0x48] ? 0 : keep;
}

const LevelModule zephyr_level = {
    .id = W_ZEPHYR,
    .shares_items = 1,
    .reload = zephyr_reload,
    .reset = zephyr_reset,
    .leave = zephyr_leave,
    .paused = zephyr_paused,
    .receive = zephyr_on_receive,
    .tick = zephyr_on_tick,
    .awarded = zephyr_awarded,
    .local_actor = zephyr_local,
    .local_anim = zephyr_local_anim,
    .send_rule = zephyr_send_rule,
    .accept = zephyr_accept,
    .keep = zephyr_keep,
};
