/* Skelos Badlands. The two lizard rounds and the bone hunt end in a zap, a
 * camera path and a reward conversation that belong to one player. NPCs 52
 * and 56 run on every client, so they are never streamed. This message
 * carries what they need: who did each step last and who took the reward. */
#include "../world/level.h"

enum { SK_ROUND1, SK_ROUND2, SK_BONES, SK_GOALS, SK_EACH = 8, SK_SLOT = 31 };
enum { SK_LIZARDS = 52, SK_BONE_NPC = 56, SK_SKELETON = 151 };
enum { SK_BRIDGE = 1, SK_AWAKE = 2 };
enum { SK_DORMANT = 1, SK_RUNNING = 2 };
#define W_SKELOS_FLAGS 0x80067148u /* bit 0 and 1: rounds, bit 2: bones */
#define W_SKELOS_BONES 0x80066FECu
#define W_SKELOS_GROUP 0x80066F30u /* group of the round in progress: shows the lizard counter */

typedef struct {
    uint8_t tag, level, toads, flags, claim[SK_GOALS];
    uint8_t round;          /* sender's own view of the round: SK_DORMANT or SK_RUNNING */
    uint16_t attempt;       /* goes up when a round starts over */
    uint8_t killed[SK_BONES]; /* lizards dead in that attempt */
    uint32_t event[SK_GOALS][SK_EACH]; /* clock << 5 | slot of the last kill or pickup */
} SkelosRoom;

static struct {
    SkelosRoom room;
    uint32_t clock;
    unsigned waiting[SK_GOALS]; /* frame at which a finished goal was first seen */
    uint8_t before[SK_GOALS][SK_EACH];
    uint32_t present; /* slots in the level */
    unsigned dying[SK_EACH];    /* frame at which a taken bone's toad was hit */
    /* The lizards, then the villagers, as the level loaded them, to start a
     * round over without reloading the players who were not at the fight. */
    uint8_t moby[SK_BONES * 2][SK_EACH][W_MOBY], ai[SK_BONES * 2][SK_EACH][W_AI_MAX];
    uint16_t world;   /* attempt this client's lizards belong to */
    unsigned failed;  /* attempt + 1 in which a lizard caught this player */
    unsigned running[SPYRO_MP_MAX_PLAYERS], dormant[SPYRO_MP_MAX_PLAYERS]; /* until this frame */
    unsigned idle;    /* frame since which nobody runs a round with kills */
    uint8_t saved;
    uint8_t removing, reload, dirty, line; /* line: AI +2 of NPC 52 to put back, + 1 */
} skelos;

static const uint8_t skelos_actors[SK_GOALS][SK_EACH] = {
    {165, 166, 167, 168, 169, 170, 171, 172},
    {29, 31, 33, 35, 38, 39, 41, 44},
    {8, 12, 14, 20, 21, 45, 46, 49},
};

/* Rows 0 and 1 are the lizards of each round, 2 and 3 the villager each eats. */
static const uint8_t skelos_cast[SK_BONES * 2][SK_EACH] = {
    {165, 166, 167, 168, 169, 170, 171, 172},
    {29, 31, 33, 35, 38, 39, 41, 44},
    {157, 158, 159, 160, 161, 162, 163, 164},
    {30, 32, 34, 36, 37, 40, 42, 43},
};

static int skelos_active(void) {
    return g_base && g_level == W_SKELOS && g_count > 229 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_SKELOS && spyro_mp_net_my_slot() >= 0;
}

static int skelos_local(int i, uint32_t type) {
    if (type == 0x62) return i == SK_LIZARDS || i == SK_BONE_NPC;
    if (type == 0x59) return !skelos.removing; /* its bone is a local child */
    /* The round 2 introduction counts its own eggs and reuses free slots. */
    return i == SK_SKELETON || (i >= g_count && (type == 0x47 || type == 0x4C));
}

/* Their deaths travel with the attempt, not as permanent despawns. */
static int skelos_lizard(int i) {
    if (g_level != W_SKELOS) return 0;
    for (int g = 0; g < SK_BONES; ++g)
        for (int k = 0; k < SK_EACH; ++k)
            if (skelos_actors[g][k] == i) return 1;
    return 0;
}

/* A player in the defeat scene still has the lost round's lizards beside its
 * villagers. Sending them would make the next attempt fail at once. */
static int skelos_stale(int i) {
    if (g_level != W_SKELOS || (!skelos.failed && skelos.world == skelos.room.attempt)) return 0;
    for (int g = 0; g < SK_BONES * 2; ++g)
        for (int k = 0; k < SK_EACH; ++k)
            if (skelos_cast[g][k] == i) return 1;
    return 0;
}

/* Round 2 villagers wait underground until 0x8007D9C4 clears AI +0x4C, once.
 * Sending one that still sleeps would bury it for good on a client that has
 * already woken it. */
static int skelos_asleep(int i) {
    if (g_level != W_SKELOS) return 0;
    for (int k = 0; k < SK_EACH; ++k)
        if (skelos_cast[SK_BONES + SK_ROUND2][k] == i) {
            const uint32_t ai = psx_mod_read_word(g_base + (uint32_t)i * W_MOBY);
            return in_ram(ai) && psx_mod_read_word(ai + 0x4C) != 0;
        }
    return 0;
}

static void skelos_send(void) {
    skelos.room.tag = 'V';
    skelos.room.level = W_SKELOS;
    if (spyro_mp_net_send_msg(&skelos.room, sizeof skelos.room)) skelos.dirty = 0;
}

static void skelos_receive(const uint8_t* msg, int from) {
    SkelosRoom in;
    memcpy(&in, msg, sizeof in);
    if (from >= 0 && from < SPYRO_MP_MAX_PLAYERS && in.attempt >= skelos.room.attempt) {
        skelos.running[from] = in.round == SK_RUNNING ? g_frame + 100 : 0;
        skelos.dormant[from] = in.round == SK_DORMANT ? g_frame + 100 : 0;
    }
    skelos.room.toads |= in.toads;
    skelos.room.flags |= in.flags & (SK_BRIDGE | SK_AWAKE);
    if (in.attempt >= skelos.room.attempt)
        for (int g = 0; g < SK_BONES; ++g)
            skelos.room.killed[g] = in.killed[g] |
                (in.attempt == skelos.room.attempt ? skelos.room.killed[g] : 0);
    if (in.attempt > skelos.room.attempt) skelos.room.attempt = in.attempt;
    for (int g = 0; g < SK_GOALS; ++g) {
        if (in.claim[g] && in.claim[g] <= SPYRO_MP_MAX_PLAYERS &&
            (!skelos.room.claim[g] || in.claim[g] < skelos.room.claim[g]))
            skelos.room.claim[g] = in.claim[g];
        for (int k = 0; k < SK_EACH; ++k) {
            const uint32_t e = in.event[g][k];
            if ((e >> 5) > 0x3FFFFFFu || e <= skelos.room.event[g][k]) continue;
            skelos.room.event[g][k] = e;
            if ((e >> 5) > skelos.clock) skelos.clock = e >> 5;
        }
    }
}

static void skelos_event(int g, int k) {
    skelos.room.event[g][k] = (++skelos.clock << 5) | (unsigned)spyro_mp_net_my_slot();
    skelos.dirty = 1;
}

static uint32_t skelos_moby(int g, int k) { return g_base + skelos_actors[g][k] * W_MOBY; }

static unsigned skelos_bones(void) {
    unsigned mask = 0;
    for (int k = 0; k < SK_EACH; ++k)
        if (skelos.room.event[SK_BONES][k]) mask |= 1u << k;
    return mask;
}

/* Whether the native script may finish goal g here. The last contributor
 * does. If they leave before claiming it, the lowest slot takes over. */
static int skelos_may_finish(int g) {
    const int slot = spyro_mp_net_my_slot();
    if (skelos.room.claim[g]) return skelos.room.claim[g] == slot + 1;
    if (skelos.present == (1u << slot)) return 1;
    if (!skelos.waiting[g]) skelos.waiting[g] = g_frame ? g_frame : 1;
    const unsigned age = g_frame - skelos.waiting[g];
    if (age < 12) return 0; /* a simultaneous last hit is still on its way */
    uint32_t last = 0;
    for (int k = 0; k < SK_EACH; ++k)
        if (skelos.room.event[g][k] > last) last = skelos.room.event[g][k];
    if (last && age < 300 && (skelos.present & (1u << (last & SK_SLOT))))
        return (last & SK_SLOT) == (unsigned)slot;
    return !(skelos.present & ((1u << slot) - 1));
}

/* Group counts read by NPC 52 before it sets a round's bit and zaps. */
static int skelos_count(CPUState* cpu) {
    if ((cpu->ra != 0x8007D520u && cpu->ra != 0x8007D568u) || !skelos_active()) return 0;
    const int g = cpu->ra == 0x8007D520u ? SK_ROUND1 : SK_ROUND2;
    g_mp_api->base(cpu);
    if (cpu->v0) skelos.waiting[g] = 0;
    else if (!skelos_may_finish(g)) cpu->v0 = 1;
    return 1;
}

static int skelos_eating(unsigned state) { return state == 4 || state == 10 || state == 11; }

static int skelos_round(void) { return skelos.room.claim[SK_ROUND1] ? SK_ROUND2 : SK_ROUND1; }

/* AI +0x3C is set for the whole group when the round starts. */
static int skelos_started(uint32_t m) {
    const uint32_t ai = psx_mod_read_word(m);
    return !gone_byte(m) && in_ram(ai) && psx_mod_read_word(ai + 0x3C);
}

static int skelos_any_started(int g) {
    for (int k = 0; k < SK_EACH; ++k)
        if (skelos_started(skelos_moby(g, k))) return 1;
    return 0;
}

static int skelos_heard(const unsigned* until) {
    for (int i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i)
        if (until[i] > g_frame && (skelos.present & (1u << i))) return 1;
    return 0;
}

/* A client that came back asleep needs the fight in progress. */
static int skelos_share(int i) {
    return skelos_lizard(i) && skelos.room.round == SK_RUNNING &&
           skelos_started(g_base + (uint32_t)i * W_MOBY) && skelos_heard(skelos.dormant);
}

/* AI +0x1C is the mound of earth over a lizard still underground. It is a
 * spawned moby, so its address only means something on this client. */
static void skelos_drop_mound(uint32_t ai) {
    const uint32_t child = psx_mod_read_word(ai + 0x1C), first = psx_mod_read_word(W_ARRAY_END);
    if (g_cpu && in_ram(child) && child >= first && (child - first) % W_MOBY == 0 &&
        !gone_byte(child) && moby_type(child) == 0x47) despawn_spawned(child);
    psx_mod_write_word(ai + 0x1C, 0);
}

static void skelos_save(void) {
    for (int g = 0; g < SK_BONES * 2; ++g)
        for (int k = 0; k < SK_EACH; ++k) {
            const uint32_t m = g_base + skelos_cast[g][k] * W_MOBY, ai = psx_mod_read_word(m);
            for (int off = 0; off < W_MOBY; ++off) skelos.moby[g][k][off] = psx_mod_read_byte(m + off);
            if (in_ram(ai))
                for (int off = 0; off < g_ai_len[skelos_cast[g][k]]; ++off)
                    skelos.ai[g][k][off] = psx_mod_read_byte(ai + off);
        }
    skelos.saved = 1;
}

/* Put a lizard or villager back as the level loaded it, alive or not. */
static void skelos_revive(int g, int k) {
    const int i = skelos_cast[g][k], lizard = g < SK_BONES;
    const uint32_t m = g_base + (uint32_t)i * W_MOBY;
    uint32_t w, ai;
    memcpy(&ai, skelos.moby[g][k], 4);
    if (skelos.moby[g][k][0x48] >= 0xFDu || !in_ram(ai) ||
        moby_type(m) != (uint32_t)(skelos.moby[g][k][0x36] | skelos.moby[g][k][0x37] << 8)) return;
    const int16_t old = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (!gone_byte(m) && old >= 0) unlink_bucket(m, old);
    if (lizard && psx_mod_read_word(m) == ai) skelos_drop_mound(ai);
    for (int off = 0; off < g_ai_len[i]; ++off) psx_mod_write_byte(ai + off, skelos.ai[g][k][off]);
    if (lizard) psx_mod_write_word(ai + 0x1C, 0); /* state 0 makes a new one */
    for (uint32_t off = 0; off < W_MOBY; off += 4) {
        if (off == 4) continue;
        memcpy(&w, skelos.moby[g][k] + off, 4);
        psx_mod_write_word(m + off, w);
    }
    memcpy(&w, skelos.moby[g][k] + 0x34, 4);
    if ((int16_t)(w & 0xFFFF) >= 0) {
        const uint32_t cell = ((uint32_t)rd(m + 12) >> 13) + (((uint32_t)rd(m + 16) >> 13) << 5);
        const uint32_t head = psx_mod_read_word(W_BUCKETS) + 4 * cell;
        psx_mod_write_word(m + 0x34, (w & 0xFFFF0000u) | cell);
        psx_mod_write_word(m + 4, psx_mod_read_word(head));
        psx_mod_write_word(head, m);
    }
    const uint32_t word = W_COLLECTED + 4u * (uint32_t)(i >> 5);
    psx_mod_write_word(word, psx_mod_read_word(word) & ~(1u << (i & 31)));
    g_desp_done[i] = 0;
    /* 0x8007D898 releases the second round's lizards the same way. */
    const uint32_t npc = psx_mod_read_word(g_base + SK_LIZARDS * W_MOBY);
    if (g == SK_ROUND2 && in_ram(npc) && (psx_mod_read_word(npc + 0x44) & 1)) wr16(ai + 0x64, 0);
    /* 0x8007D9C4 raises its villagers once. */
    if (g == SK_BONES + SK_ROUND2 && in_ram(npc) && (psx_mod_read_word(npc + 0x44) & 2) &&
        psx_mod_read_word(ai + 0x4C)) {
        psx_mod_write_word(ai + 0x4C, 0);
        if (!psx_mod_read_byte(m + 0x4C)) {
            psx_mod_write_byte(m + 0x4D, 1);
            psx_mod_write_word(m + 0x14, psx_mod_read_word(m + 0x14) + 0xFA0);
        }
        psx_mod_write_byte(m + 0x4C, 0x32);
    }
}

/* Within reach of where any of the round's lizards started or of the
 * villager it goes for. */
static int skelos_at_round(const Player* p, int g) {
    for (int k = 0; k < SK_EACH; ++k) {
        int32_t at[3];
        memcpy(at, skelos.moby[g][k] + 12, sizeof at);
        if (dist2(p, at[0], at[1], at[2]) < 10000LL * 10000) return 1;
        const uint32_t m = g_base + skelos_cast[SK_BONES + g][k] * W_MOBY;
        if (dist2(p, rd(m + 12), rd(m + 16), rd(m + 20)) < 10000LL * 10000) return 1;
    }
    return 0;
}

static int skelos_peer_at_round(const SpyroMpPeer* peers, int n, int g, int playing) {
    for (int i = 0; i < n; ++i) {
        if (peers[i].cur.level != W_SKELOS || (playing && peers[i].cur.game_state != 0)) continue;
        Player p = {0};
        memcpy(&p.x, peers[i].cur.block + 0, 4);
        memcpy(&p.y, peers[i].cur.block + 4, 4);
        memcpy(&p.z, peers[i].cur.block + 8, 4);
        if (skelos_at_round(&p, g)) return 1;
    }
    return 0;
}

/* 0x8007C470 sets the group only on the client that starts the round. The
 * others need it for the counter, and 0x8007D538 clears it only for the one
 * who finishes. */
static void skelos_counter(const Player* me) {
    const int g = skelos_round();
    const uint32_t group = psx_mod_read_word(W_SKELOS_GROUP);
    for (int k = SK_ROUND1; k <= SK_ROUND2; ++k)
        if (group && group == skelos.moby[k][0][0x43] && skelos.room.claim[k] &&
            skelos.room.claim[k] != spyro_mp_net_my_slot() + 1)
            psx_mod_write_word(W_SKELOS_GROUP, 0);
    if (!group && !skelos.failed && !skelos.room.claim[g] && skelos.world == skelos.room.attempt &&
        skelos_any_started(g) && skelos_at_round(me, g))
        psx_mod_write_word(W_SKELOS_GROUP, skelos.moby[g][0][0x43]);
}

/* This player reloaded. As in single player, that starts the current round
 * over, unless they just died while someone else keeps fighting. */
static void skelos_reloaded(const SpyroMpPeer* peers, int n) {
    const int g = skelos_round();
    int again = !skelos.room.claim[g] && (skelos.failed || skelos.room.killed[g]);
    if (skelos.failed) again = again && skelos.failed == skelos.room.attempt + 1u;
    else if (again && skelos_peer_at_round(peers, n, g, 1)) again = 0;
    if (again) {
        ++skelos.room.attempt;
        skelos.room.killed[g] = 0;
        skelos.dirty = 1;
    }
    skelos.failed = 0;
    skelos.world = skelos.room.attempt; /* the reload brought every lizard back */
}

/* Before any packet: only native code has run since the last tick, so a new
 * hit or bone is this player's own. */
static void skelos_sample(int slot, const SpyroMpPeer* peers, int n) {
    skelos.present = 1u << slot;
    for (int i = 0; i < n; ++i)
        if (peers[i].cur.level == W_SKELOS && peers[i].slot >= 0 && peers[i].slot < SPYRO_MP_MAX_PLAYERS)
            skelos.present |= 1u << peers[i].slot;
    if (skelos.reload) {
        memset(skelos.before, 0xFF, sizeof skelos.before);
        memset(skelos.waiting, 0, sizeof skelos.waiting);
        memset(skelos.dying, 0, sizeof skelos.dying);
        skelos.line = 0;
        skelos.reload = 0;
        if (skelos.saved) skelos_reloaded(peers, n);
    }
    if (!skelos.saved) skelos_save();
    if (skelos.world == skelos.room.attempt)
        for (int g = 0; g < SK_BONES; ++g)
            for (int k = 0; k < SK_EACH; ++k)
                if (!(skelos.room.killed[g] & (1u << k)) && gone_byte(skelos_moby(g, k))) {
                    skelos.room.killed[g] |= 1u << k;
                    skelos.dirty = 1;
                }
    for (int g = 0; g < SK_BONES; ++g)
        for (int k = 0; k < SK_EACH; ++k)
            if (skelos.before[g][k] < 5 && psx_mod_read_byte(skelos_moby(g, k) + 0x48) == 5)
                skelos_event(g, k);
    for (int k = 0; k < SK_EACH; ++k) {
        const uint32_t m = skelos_moby(SK_BONES, k), ai = psx_mod_read_word(m);
        if (moby_type(m) != 0x59) continue;
        if (psx_mod_read_byte(m + 0x48) == 4 && !(skelos.room.toads & (1u << k))) {
            skelos.room.toads |= 1u << k;
            skelos.dirty = 1;
        }
        if (in_ram(ai) && psx_mod_read_word(ai + 0x1C) && !skelos.room.event[SK_BONES][k])
            skelos_event(SK_BONES, k);
    }
    const unsigned flags = psx_mod_read_byte(W_SKELOS_FLAGS);
    for (int g = 0; g < SK_GOALS; ++g)
        if ((flags & (1u << g)) && !skelos.room.claim[g]) {
            skelos.room.claim[g] = (uint8_t)(slot + 1);
            skelos.dirty = 1;
        }
    const uint32_t ai = psx_mod_read_word(g_base + SK_LIZARDS * W_MOBY);
    if (!in_ram(ai)) return;
    unsigned shared = skelos.room.flags;
    /* 0x8007DC78 clears the terrain id once the bridge starts. 0x8007D7E4
     * marks round 2 as running after its introduction. */
    if (psx_mod_read_word(ai + 0x3C) == UINT32_MAX && psx_mod_read_byte(ai + 2)) shared |= SK_BRIDGE;
    if (psx_mod_read_word(ai + 0x44) & 1) shared |= SK_AWAKE;
    if (shared != skelos.room.flags) skelos.dirty = 1;
    skelos.room.flags = (uint8_t)shared;
}

/* Everyone drops every bone. A taken bone disappears for the others, and a
 * toad whose bone is taken never comes back. */
static void skelos_project_bones(void) {
    const unsigned taken = skelos_bones();
    for (int k = 0; k < SK_EACH; ++k) {
        const uint32_t m = skelos_moby(SK_BONES, k), ai = psx_mod_read_word(m);
        if (moby_type(m) != 0x59 || !in_ram(ai)) continue;
        if (taken & (1u << k)) {
            if (!psx_mod_read_word(ai + 0x1C)) psx_mod_write_word(ai + 0x1C, 1);
            /* Let a nearby death play. A distant toad stops updating and
             * would stay frozen in state 4. */
            if (psx_mod_read_byte(m + 0x48) == 4) {
                if (!skelos.dying[k]) skelos.dying[k] = g_frame ? g_frame : 1;
            } else skelos.dying[k] = 0;
            if (!gone_byte(m) && (!skelos.dying[k] || g_frame - skelos.dying[k] > 180)) {
                skelos.removing = 1;
                despawn_local(skelos_actors[SK_BONES][k]);
                skelos.removing = 0;
            }
        } else if ((skelos.room.toads & (1u << k)) && !gone_byte(m) && !psx_mod_read_byte(m + 0x48))
            psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
    }
    const uint32_t first = psx_mod_read_word(W_ARRAY_END), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (taken && g_cpu && in_ram(first) && in_ram(limit))
        for (uint32_t bone = first; bone < limit; bone += W_MOBY) {
            if (gone_byte(bone) || moby_type(bone) != 0x65) continue;
            const uint32_t data = psx_mod_read_word(bone);
            if (!in_ram(data)) continue;
            const uint32_t toad = psx_mod_read_word(data);
            for (int k = 0; k < SK_EACH; ++k)
                if ((taken & (1u << k)) && toad == skelos_moby(SK_BONES, k)) {
                    despawn_spawned(bone);
                    break;
                }
        }
    if (!taken || (psx_mod_read_byte(W_SKELOS_FLAGS) & 4)) return;
    /* NPC 56 starts the reward at eight. Only one player may see that
     * number before the reward is claimed. */
    unsigned bones = popcount8(taken);
    if (bones == SK_EACH) {
        if (!skelos.waiting[SK_BONES]) skelos.waiting[SK_BONES] = g_frame ? g_frame : 1;
        if (!skelos_may_finish(SK_BONES)) --bones;
    }
    if (psx_mod_read_word(W_SKELOS_BONES) != bones) psx_mod_write_word(W_SKELOS_BONES, bones);
}

/* Someone else took the reward of goal g. Catch up without the zap and
 * leave the conversation waiting for when this player walks up. */
static void skelos_settle(uint32_t ai52) {
    unsigned flags = psx_mod_read_byte(W_SKELOS_FLAGS);
    const uint32_t npc52 = g_base + SK_LIZARDS * W_MOBY, npc56 = g_base + SK_BONE_NPC * W_MOBY;
    const uint32_t ai56 = psx_mod_read_word(npc56);
    const unsigned me = (unsigned)spyro_mp_net_my_slot() + 1;
    if (skelos.room.claim[SK_BONES] && skelos.room.claim[SK_BONES] != me && !(flags & 4) &&
        !psx_mod_read_byte(npc56 + 0x48) && in_ram(ai56)) {
        psx_mod_write_word(W_SKELOS_BONES, SK_EACH);
        psx_mod_write_byte(W_SKELOS_FLAGS, (uint8_t)(flags |= 4));
        psx_mod_write_byte(ai56 + 5, 2);
    }
    if (psx_mod_read_byte(npc52 + 0x48)) return; /* talking or in a camera path */
    if (skelos.line) {
        if (psx_mod_read_byte(ai52 + 2) == 5) psx_mod_write_byte(ai52 + 2, skelos.line - 1);
        skelos.line = 0;
    }
    if ((skelos.room.flags & SK_BRIDGE) && psx_mod_read_word(ai52 + 0x3C) != UINT32_MAX) {
        const CPUState saved = *g_cpu;
        g_cpu->a0 = psx_mod_read_word(ai52 + 0x3C);
        g_cpu->a1 = 0xFC;
        g_cpu->a2 = 0;
        g_anim_remote = 1;
        g_mp_api->call(g_cpu, W_ANIM_FN);
        g_anim_remote = 0;
        *g_cpu = saved;
        psx_mod_write_word(ai52 + 0x3C, UINT32_MAX);
    }
    for (int g = SK_ROUND1; g <= SK_ROUND2; ++g) {
        if (!skelos.room.claim[g] || skelos.room.claim[g] == me || (flags & (1u << g))) continue;
        if (g == SK_ROUND2 && !(flags & 1)) continue;
        psx_mod_write_byte(W_SKELOS_FLAGS, (uint8_t)(flags |= 1u << g));
        if (g == SK_ROUND2) psx_mod_write_byte(ai52 + 2, 4);
        else psx_mod_write_byte(npc52 + 0x48, 94); /* walk to the second post */
        psx_mod_write_byte(ai52 + 5, 2);
        return;
    }
    /* 0x8007D8BC swaps the villagers while state 1 runs. Line 5 leaves that
     * state at once, as after a reload, without a conversation. */
    if (skelos.room.claim[SK_ROUND1] && skelos.room.claim[SK_ROUND1] != me && (flags & 1) && !(psx_mod_read_word(ai52 + 0x44) & 2)) {
        skelos.line = psx_mod_read_byte(ai52 + 2) + 1;
        psx_mod_write_byte(ai52 + 2, 5);
        psx_mod_write_byte(npc52 + 0x48, 1);
        return;
    }
    /* 0x8007D7B4 wakes the second round's lizards from state 91, which then
     * returns to idle by itself. */
    if ((skelos.room.flags & SK_AWAKE) && (flags & 3) == 1 &&
        !(psx_mod_read_word(ai52 + 0x44) & 1))
        psx_mod_write_byte(npc52 + 0x48, 91);
}

static void skelos_project(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t ai = psx_mod_read_word(g_base + SK_LIZARDS * W_MOBY);
    if (g_cpu && in_ram(ai)) skelos_settle(ai);
    skelos_project_bones();
    /* A lizard that reaches a villager locks Spyro, takes the camera and
     * reloads. Keep that for the players at the fight, even while they are
     * reloading. A scene that already runs here must reach its end. */
    const int company = (skelos.present & ~(1u << me->slot)) != 0;
    int caught = 0;
    for (int g = 0; g < SK_BONES; ++g)
        for (int k = 0; k < SK_EACH; ++k) {
            const uint32_t m = skelos_moby(g, k);
            const int32_t x = rd(m + 12), y = rd(m + 16), z = rd(m + 20);
            if (skelos_eating(psx_mod_read_byte(m + 0x48)) && company && !skelos.failed &&
                dist2(me, x, y, z) > 10000LL * 10000 && !skelos_at_round(me, g)) {
                /* Wait in place, mouth open. Its path has ended: walking
                 * again takes it off the floor and down to z 0. */
                psx_mod_write_byte(m + 0x49, 0);
                psx_mod_write_byte(m + 0x48, 2);
                /* Nobody is there to lose, so start over without a scene. */
                if (!skelos.room.claim[g] && skelos.world == skelos.room.attempt &&
                    !skelos_peer_at_round(peers, n, g, 0)) {
                    ++skelos.room.attempt;
                    skelos.room.killed[g] = 0;
                    skelos.dirty = 1;
                }
            }
            caught |= skelos_eating(psx_mod_read_byte(m + 0x48));
        }
    /* A distant lizard can pass through these states without a scene. */
    if (!(psx_mod_read_word(0x8006A1FCu) & 2)) skelos.failed = 0;
    else if (caught && !skelos.failed) skelos.failed = skelos.world + 1u;
    /* After a reload only the first lizard of round 2 updates, and it starts
     * the others. With that one dead nobody could start the round again, so
     * a round with kills that nobody is running starts over. */
    const int g0 = skelos_round(), running = skelos_any_started(g0);
    skelos.room.round = skelos.failed || skelos.room.claim[g0] ? 0 :
        !running ? SK_DORMANT : skelos_at_round(me, g0) ? SK_RUNNING : 0;
    if (running || skelos.failed || skelos.room.claim[g0] || !skelos.room.killed[g0] ||
        skelos.world != skelos.room.attempt || skelos_heard(skelos.running)) skelos.idle = 0;
    else if (!skelos.idle) skelos.idle = g_frame ? g_frame : 1;
    else if (g_frame - skelos.idle > 120) {
        ++skelos.room.attempt;
        skelos.room.killed[g0] = 0;
        skelos.idle = 0;
        skelos.dirty = 1;
    }
    /* A caught player is about to reload. Changing the lizards now would
     * leave Spyro locked in the scene. */
    if (skelos.world != skelos.room.attempt && !skelos.failed) {
        for (int g = 0; g < SK_BONES; ++g)
            for (int k = 0; k < SK_EACH && !skelos.room.claim[g]; ++k) {
                skelos_revive(g, k);
                skelos_revive(SK_BONES + g, k);
            }
        skelos.world = skelos.room.attempt;
        psx_mod_write_word(W_SKELOS_GROUP, 0); /* the next start sets it */
    }
    for (int g = 0; g < SK_BONES; ++g)
        for (int k = 0; k < SK_EACH; ++k) {
            if (skelos.world == skelos.room.attempt && !skelos.failed &&
                (skelos.room.claim[g] || (skelos.room.killed[g] & (1u << k))))
                despawn_local(skelos_actors[g][k]);
            skelos.before[g][k] = psx_mod_read_byte(skelos_moby(g, k) + 0x48);
        }
    skelos_counter(me);
    if (n && (skelos.dirty || g_frame % 30 == 0))
        skelos_send();
}

static int skelos_local_anim(uint32_t id) { return !id; }   /* Bridge, shared by NPC 52 */

static int skelos_awarded(void) {
    return psx_mod_read_byte(W_LEVEL_ORBS + 10) || psx_mod_read_byte(W_TALISMANS + 10);
}

static void skelos_reload(void) { skelos.reload = 1; }

static void skelos_leave(unsigned why) {
    (void)why;
    memset(&skelos, 0, sizeof skelos);
}

static void skelos_paused(uint32_t state) {
    if ((state == 1 || state == 4) && skelos.room.tag && g_frame % 30 == 0) skelos_send();
}

static int skelos_on_receive(const Packet* p) {
    if (!room_packet(p, W_SKELOS, sizeof(SkelosRoom))) return 0;
    if (skelos_active()) skelos_receive(p->msg, p->from);
    return 1;
}

static void skelos_on_sample(const Tick* t) {
    if (skelos_active()) skelos_sample(t->me->slot, t->peers, t->n_peers);
}

static void skelos_tick(const Tick* t) {
    if (skelos_active()) skelos_project(t->me, t->peers, t->n_peers);
}

static unsigned skelos_send_rule(int i, uint32_t m, uint32_t type, int slot) {
    (void)type;
    (void)slot;
    if (skelos_stale(i) || skelos_asleep(i)) return SEND_NEVER;
    if (skelos_lizard(i) && !skelos_started(m)) return SEND_NEVER; /* asleep, nothing to tell */
    return skelos_share(i) ? SEND_FAR | SEND_UNOWNED | SEND_UNCHANGED : 0;
}

static int skelos_refuse(const Snapshot* s) {
    if (skelos_stale(s->index)) return 1;
    if (s->type != 0x49) return 0;
    const unsigned ours = psx_mod_read_byte(s->moby + 0x48), theirs = s->src[0x48];
    /* The scene belongs to its player, here or there. */
    if (skelos_eating(theirs) || skelos_eating(ours)) return 1;
    /* State 5 is a hit that ends in death: the closest player may not know yet. */
    return ours == 5 && theirs != 5;
}

static int skelos_keep(const Snapshot* s, const Tick* t, int keep) {
    (void)t;
    if (s->type == 0x49 && s->ai_len > 0x3C && !skelos_started(s->moby) &&
        memcmp(s->src + W_MOBY + 0x3C, "\0\0\0", 4)) return 0;
    return keep;
}

static int skelos_moby_word(const Snapshot* s, uint32_t off, uint32_t* word) {
    if (s->type == 0x49 && off == 0x18) *word &= ~0x10000u;
    return 1;
}

static int skelos_ai_word(const Snapshot* s, int off, uint32_t* word) {
    if (s->type != 0x49 || off != 0x1C) return 1;
    if (!*word) skelos_drop_mound(s->ai);   /* our own mound, until it comes out */
    return 0;
}

const LevelModule skelos_level = {
    .id = W_SKELOS,
    .reload = skelos_reload,
    .leave = skelos_leave,
    .paused = skelos_paused,
    .sample = skelos_on_sample,
    .receive = skelos_on_receive,
    .tick = skelos_tick,
    .awarded = skelos_awarded,
    .local_actor = skelos_local,
    .local_anim = skelos_local_anim,
    .own_removal = skelos_lizard,
    .send_rule = skelos_send_rule,
    .refuse = skelos_refuse,
    .keep = skelos_keep,
    .moby_word = skelos_moby_word,
    .ai_word = skelos_ai_word,
    .on_group_count = skelos_count,
};
