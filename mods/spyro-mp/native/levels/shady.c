/* Shady Oasis. Bruno, Grundy, the hippo and its berries lock, film or zap the
 * local Spyro, or point at actors each client spawned for itself, so they run
 * locally. This message carries what they share: the thieves that fell, the
 * round of brothers to bash, and where one player's hippo is. The others see a
 * copy of that hippo. The zap and the thanks of both orbs are for whoever ends
 * the challenge. */
#include "levels.h"

enum { SH_HIPPO = 1, SH_BRUNO = 12, SH_GRUNDY = 31, SH_THIEVES = 3, SH_WALLS = 5, SH_BERRIES = 9, SH_OFFERS = 4 };
enum { SH_WON_LAMPS = 1, SH_WON_ROUND = 2, SH_WON_AGAIN = 4, SH_HUNT = 8 }; /* the first three as in W_LEVEL_FLAGS */
enum { SH_LEAD_HIPPO = 1, SH_LEAD_ROUND = 2, SH_IN_ROUND = 4,
       SH_LAST_THIEF = 8, SH_LAST_BROTHER = 16 };  /* ended that challenge */

#define SH_ARENA 16000             /* around Grundy: we play along */
#define W_SHADY_ORBS   (W_LEVEL_ORBS + 16)

#define W_SHADY_COUNT  0x80066FECu /* thieves caught */
#define W_SHADY_HUD    0x80066F30u /* 2 during a round */
#define W_SHADY_BASHED 0x80067084u
#define W_SHADY_GOAL   0x80067088u
#define W_SHADY_SPAWN  0x800670B4u /* pointer to the level's spawn function */
#define SH_BROTHER 0x21Eu
#define SH_BERRY   0x187u
#define SH_ROCK    0x182u

typedef struct {
    int32_t pos[3];
    uint8_t turn[4], anim[5];     /* moby +0x44 and +0x3C */
    uint8_t state, step, zone;    /* +0x48, +0x49 and +0x52 */
    uint8_t line;                 /* AI +2 */
    int16_t node, wall;           /* path cursor and AI +0x38 */
} ShadyHippo;

typedef struct {
    int32_t pos[3], speed[4];     /* speed: the berry's AI +0..+0xF */
} ShadyBerry;

typedef struct {
    uint8_t tag, level;
    uint8_t facts, leads;
    uint8_t thieves;              /* hit or gone */
    uint8_t walls;                /* broken */
    uint8_t attempt, stage, goal; /* the round against the tide */
    uint8_t drops;                /* rounds the sender left without ending them */
    uint16_t saved;               /* brothers bashed in it */
    uint8_t heir;                 /* slot + 1 the hippo goes to */
    uint8_t face[2], faces[2];    /* Bruno, Grundy: where each looked last; how many conversations */
    uint8_t berries, offers;      /* in `berry`; berries a follower shook loose so far */
    ShadyHippo hippo;
    int32_t berry[SH_BERRIES][3];
    ShadyBerry offer[SH_OFFERS];
} ShadyRoom;

static struct {
    ShadyRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint8_t offered[SPYRO_MP_MAX_PLAYERS], known[SPYRO_MP_MAX_PLAYERS];
    uint32_t base, tick;          /* load the actor state below belongs to */
    unsigned present;
    uint16_t arena;               /* slots near Grundy and alive */
    int64_t far[SPYRO_MP_MAX_PLAYERS]; /* squared distance of each to the hippo, -1 = not playing */
    uint8_t loaded, reload, dirty, shared;
    /* thieves */
    uint8_t fled[SH_THIEVES];     /* state on the last tick */
    unsigned hit[SH_THIEVES], broke[SH_WALLS], lamps_since;
    /* round */
    uint8_t active, copy, before, spawned; /* a round runs here; it is someone's; stage to go back to */
    uint8_t held;                 /* our Grundy counted them all but the end is not ours */
    int leader;
    uint8_t drops;
    unsigned round_since, widowed;
    uint32_t brother[16];
    /* hippo */
    uint8_t follow, nearer;
    unsigned orphan;
    uint32_t berry[SH_BERRIES];   /* seen on the last tick */
    unsigned born[SH_BERRIES];
    uint32_t planted[SH_BERRIES]; /* put here for the leader's */
    uint32_t rock[5];
    uint8_t talking;
} shady;

static const uint8_t shady_thief[SH_THIEVES] = {13, 34, 35};
static const uint8_t shady_wall[SH_WALLS] = {8, 9, 10, 11, 32}, shady_post[SH_WALLS] = {26, 27, 28, 29, 33};
static const uint8_t shady_thrower[5] = {7, 24, 25, 148, 153};

static uint32_t shady_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static uint32_t shady_ai(int i) { return psx_mod_read_word(shady_moby(i)); }

static uint8_t shady_byte(int i, uint32_t off) { return psx_mod_read_byte(shady_moby(i) + off); }

static int shady_active(void) {
    return g_base && g_level == W_SHADY && g_count == 205 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_SHADY && spyro_mp_net_my_slot() >= 0;
}

static int shady_local(int i, uint32_t type) {
    /* 0x188 Bruno and Grundy, 0x186 bushes, 0x20D, 0x20E and 0x1F4 the walls. */
    return i == SH_HIPPO || type == 0x188 || type == 0x186 || type == 0x20D || type == 0x20E || type == 0x1F4;
}

static int shady_here(int slot) {
    return slot != spyro_mp_net_my_slot() && (shady.present & (1u << slot)) && shady.heard[slot] &&
           g_frame - shady.heard[slot] < 360;
}

static int shady_company(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (shady_here(slot)) return 1;
    return 0;
}

/* The lowest other slot with `bit`, or -1. */
static int shady_other(uint8_t bit) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (shady_here(slot) && (shady.peer[slot].leads & bit)) return slot;
    return -1;
}

/* ---- the lamps ---- */

/* 0x34 and 0x35: hit. A hit that came in from the network was applied on this
 * same tick, right before us. */
static void shady_thieves_sample(void) {
    ShadyRoom* r = &shady.room;
    const uint8_t before = r->thieves;
    for (int j = 0; j < SH_THIEVES; ++j) {
        const int i = shady_thief[j];
        const uint8_t bit = (uint8_t)(1u << j), state = shady_byte(i, 0x48);
        const int down = state == 0x34 || state == 0x35, was = shady.fled[j] == 0x34 || shady.fled[j] == 0x35;
        if (state != 0x31 && state) r->facts |= SH_HUNT;
        if (gone_byte(shady_moby(i))) r->thieves |= bit;
        else if (down && !was && g_applied_at[i] != g_frame && !(r->thieves & bit)) {
            r->thieves |= bit;
            if (r->thieves == 7) r->leads |= SH_LAST_THIEF;
        }
        shady.fled[j] = state;
    }
    if (r->thieves != 7 || (r->facts & SH_WON_LAMPS)) r->leads &= (uint8_t)~SH_LAST_THIEF;
    if (before != r->thieves) shady.dirty = 1;
}

/* Whoever ends a challenge claims it. If nobody did (two last hits at once, or
 * they died before the thanks) the lowest slot able to takes it. */
static int shady_claim(uint8_t bit, unsigned* since, int able) {
    const int me = spyro_mp_net_my_slot(), other = shady_other(bit);
    uint8_t* leads = &shady.room.leads;
    if (*leads & bit) {
        if (other < 0 || me < other) { *since = 0; return 1; }
        *leads &= (uint8_t)~bit;
        shady.dirty = 1;
    }
    if (other >= 0) { *since = 0; return 0; }
    if (!*since) *since = g_frame;
    if (!able || g_frame - *since < 45 + 45u * (unsigned)me) return 0;
    *leads |= bit;
    *since = 0;
    shady.dirty = 1;
    return 1;
}

static void shady_lamps_tick(void) {
    ShadyRoom* r = &shady.room;
    const uint32_t ai = shady_ai(SH_BRUNO);
    unsigned caught = 0;
    for (int j = 0; j < SH_THIEVES; ++j) {
        const int i = shady_thief[j];
        const uint32_t m = shady_moby(i);
        if (gone_byte(m)) { ++caught; shady.hit[j] = 0; continue; }
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (r->thieves & (1u << j)) {
            /* One outside the update radius never reads the hit. */
            if (!shady.hit[j]) shady.hit[j] = g_frame;
            if (g_frame - shady.hit[j] > 150) moby_hide(i);
            else if (state != 0x34 && state != 0x35) psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
        } else if (state == 0x31 && (r->facts & SH_HUNT)) psx_mod_write_byte(m + 0x49, 0x32); /* Bruno asked someone */
    }
    psx_mod_write_word(W_SHADY_COUNT, caught);
    if (r->thieves != 7 || (r->facts & SH_WON_LAMPS) || !in_ram(ai)) { shady.lamps_since = 0; return; }
    /* AI +0x64 counts down to the zap at 0x8007D40C. */
    if (!shady_claim(SH_LAST_THIEF, &shady.lamps_since, 1)) wr16(ai + 0x64, 0xB4);
}

/* ---- Grundy's brothers ---- */

static int shady_goal(void) { return (int)psx_mod_read_word(W_SHADY_GOAL); }

static int shady_is_brother(uint32_t m) {
    return m && in_ram(m) && !gone_byte(m) && moby_type(m) == SH_BROTHER && psx_mod_read_byte(m + 0x3A) == SH_GRUNDY;
}

/* AI +0x46 counts the ones that came out; the newest is the one we do not know yet. */
static void shady_round_sample(void) {
    ShadyRoom* r = &shady.room;
    const uint32_t ai = shady_ai(SH_GRUNDY);
    const int on = in_ram(ai) && psx_mod_read_byte(ai + 0x3F);
    if (!on) {
        if (shady.active) {
            shady.active = shady.copy = shady.held = 0;
            r->leads &= (uint8_t)~(SH_LEAD_ROUND | SH_IN_ROUND);
            shady.dirty = 1;
        }
        return;
    }
    if (!shady.active) {          /* we accepted */
        shady.active = 1;
        shady.copy = shady.held = 0;
        shady.round_since = 0;
        shady.spawned = 0;
        memset(shady.brother, 0, sizeof shady.brother);
        ++r->attempt;
        r->saved = 0;
        r->stage = psx_mod_read_byte(ai + 0x3E);
        r->goal = (uint8_t)shady_goal();
        r->leads = (uint8_t)((r->leads & ~SH_LAST_BROTHER) | SH_LEAD_ROUND | SH_IN_ROUND);
        shady.dirty = 1;
    }
    const uint8_t out = psx_mod_read_byte(ai + 0x46);
    if (out > shady.spawned) {
        const uint32_t end = psx_mod_read_word(W_SPAWN_LIMIT);
        for (uint32_t m = psx_mod_read_word(W_ARRAY_END); in_ram(m) && m < end; m += W_MOBY) {
            if (psx_mod_read_byte(m + 0x48) == 0xFF) break;
            if (!shady_is_brother(m)) continue;
            int known = 0;
            for (int k = 0; k < 16; ++k) known |= shady.brother[k] == m;
            if (!known && out <= 16) shady.brother[out - 1] = m;
        }
        shady.spawned = out;
    }
    const uint16_t before = r->saved, full = (uint16_t)((1u << r->goal) - 1);
    for (int k = 0; k < r->goal && k < 16; ++k) {
        if (!shady.brother[k]) continue;
        if (!shady_is_brother(shady.brother[k])) { shady.brother[k] = 0; continue; }
        const uint8_t state = psx_mod_read_byte(shady.brother[k] + 0x48);
        if (state == 2 || state == 3) r->saved |= (uint16_t)(1u << k);
    }
    if (before != r->saved) {
        if (r->saved == full) r->leads |= SH_LAST_BROTHER;
        shady.dirty = 1;
    }
}

/* Grundy as at 0x8007D958, with the brothers saved so far. */
static void shady_round_join(int slot) {
    const uint32_t g = shady_moby(SH_GRUNDY), ai = shady_ai(SH_GRUNDY);
    const ShadyRoom* p = &shady.peer[slot];
    ShadyRoom* r = &shady.room;
    if (!in_ram(ai) || !p->goal || p->goal > 15) return;
    if ((int8_t)(p->attempt - r->attempt) > 0 || !r->saved) { r->attempt = p->attempt; r->saved = p->saved; }
    r->stage = p->stage;
    r->goal = p->goal;
    uint8_t first = 0;
    while (first < p->goal && (r->saved & (1u << first))) ++first;
    if (first >= p->goal) return;
    shady.before = psx_mod_read_byte(ai + 0x3E);
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(ai + 0x50 + 4 * c, psx_mod_read_word(g + 12 + 4 * c));
    wr16(ai + 0x5C, psx_mod_read_byte(g + 0x46));
    psx_mod_write_byte(ai + 0x3E, p->stage);
    if (psx_mod_read_byte(ai + 5) == 1) psx_mod_write_byte(ai + 5, 0); /* no greeting right after the round */
    psx_mod_write_byte(ai + 0x46, first);
    psx_mod_write_byte(ai + 0x47, first);
    psx_mod_write_byte(ai + 0x48, 0);
    wr16(ai + 0x4A, 0x14);
    wr16(ai + 0x66, 0);
    psx_mod_write_byte(g + 0x49, 0);
    psx_mod_write_word(g + 8, 0);
    psx_mod_write_word(W_SHADY_GOAL, p->goal);
    psx_mod_write_word(W_SHADY_BASHED, first);
    psx_mod_write_word(W_SHADY_HUD, 2);
    psx_mod_write_byte(ai + 0x3F, 1);
    moby_anim(g, 3);
    psx_mod_write_byte(g + 0x48, 3);
    memset(shady.brother, 0, sizeof shady.brother);
    shady.spawned = first;
    shady.active = shady.copy = 1;
    shady.held = 0;
    shady.leader = slot;
    shady.drops = p->drops;
    shady.widowed = shady.round_since = 0;
    r->leads = (uint8_t)((r->leads & ~(SH_LAST_BROTHER | SH_LEAD_ROUND)) | SH_IN_ROUND);
    shady.dirty = 1;
}

/* The round ends here without a scene: he goes back to where he waits. */
static void shady_round_stop(uint8_t stage) {
    const uint32_t g = shady_moby(SH_GRUNDY), ai = shady_ai(SH_GRUNDY);
    const uint32_t end = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(ai) || !g_cpu) return;
    for (uint32_t m = psx_mod_read_word(W_ARRAY_END); in_ram(m) && m < end; m += W_MOBY) {
        if (psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (!shady_is_brother(m)) continue;
        const uint32_t mind = psx_mod_read_word(m);
        if (in_ram(mind) && (int32_t)psx_mod_read_word(mind + 0x14) >= 0) /* its cry, as at 0x80082794 */
            call_native(0x80050A40u, psx_mod_read_word(mind + 0x14), 0, 0);
        despawn_spawned(m);
    }
    uint32_t home[3];
    for (uint32_t c = 0; c < 3; ++c) home[c] = psx_mod_read_word(ai + 0x50 + 4 * c);
    for (uint32_t b = 0x54; b < 0x58; ++b) psx_mod_write_byte(g + b, 0);
    psx_mod_write_byte(g + 0x46, (uint8_t)rd16(ai + 0x5C));
    moby_place(g, home, psx_mod_read_word(g + 0x44));
    psx_mod_write_byte(g + 0x48, 0);
    psx_mod_write_byte(g + 0x49, 0);
    moby_anim(g, 0);
    psx_mod_write_byte(ai + 0x3E, stage);
    psx_mod_write_byte(ai + 0x3F, 0);
    psx_mod_write_byte(ai + 0x48, 0);
    if (psx_mod_read_word(W_SHADY_HUD) == 2) psx_mod_write_word(W_SHADY_HUD, 0);
    psx_mod_write_word(W_SHADY_BASHED, 0);
    memset(shady.brother, 0, sizeof shady.brother);
    shady.active = shady.copy = shady.held = 0;
    shady.room.leads &= (uint8_t)~(SH_LEAD_ROUND | SH_IN_ROUND | SH_LAST_BROTHER);
    shady.dirty = 1;
}

static void shady_round_tick(void) {
    ShadyRoom* r = &shady.room;
    const int me = spyro_mp_net_my_slot(), other = shady_other(SH_LEAD_ROUND);
    const uint32_t ai = shady_ai(SH_GRUNDY);
    const uint16_t near = (uint16_t)(shady.arena & (1u << me));
    if (!in_ram(ai)) return;
    if (!shady.active) {
        /* 1: we are talking to him. */
        if (other >= 0 && near && psx_mod_read_word(W_LEVEL_TICK) > 60 && shady_byte(SH_GRUNDY, 0x48) < 2 &&
            !(r->facts & (shady.peer[other].stage < 5 ? SH_WON_ROUND : SH_WON_AGAIN))) shady_round_join(other);
        return;
    }
    const uint8_t won = r->stage < 5 ? SH_WON_ROUND : SH_WON_AGAIN;
    const uint16_t full = (uint16_t)((1u << r->goal) - 1);
    if (r->facts & won) {         /* someone was thanked */
        shady_round_stop(r->stage < 5 ? 4 : 8);
        return;
    }
    /* Two accepted at once: the lower slot keeps the tide. */
    if (other >= 0 && !shady.copy && other < me) {
        shady.copy = 1;
        shady.before = (uint8_t)(r->stage - 1);
        shady.leader = other;
        shady.drops = shady.peer[other].drops;
        r->leads &= (uint8_t)~SH_LEAD_ROUND;
        shady.dirty = 1;
    }
    /* Out of reach his script stops: whoever is still there goes on. */
    if (!near) {
        int others = 0;
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
            others |= shady_here(slot) && (shady.arena & (1u << slot)) && (shady.peer[slot].leads & SH_IN_ROUND);
        if (shady.copy || others) {
            const uint8_t stage = shady.copy ? shady.before : (uint8_t)(r->stage - 1);
            if (!shady.copy) ++r->drops;
            shady_round_stop(stage);
            return;
        }
    }
    if (shady.copy) {
        if (other >= 0) {
            shady.leader = other;
            shady.drops = shady.peer[other].drops;
            shady.widowed = 0;
        } else if (shady_here(shady.leader) && shady.peer[shady.leader].drops == shady.drops && r->saved != full) {
            shady_round_stop(shady.before); /* a brother sank */
            return;
        } else if (r->saved != full) {
            if (!shady.widowed) shady.widowed = g_frame;
            if (g_frame - shady.widowed > 30u * (unsigned)me) {
                shady.copy = 0;
                shady.widowed = 0;
                r->leads |= SH_LEAD_ROUND;
                shady.dirty = 1;
            }
        }
    }
    for (int k = 0; k < r->goal; ++k) {
        const uint32_t m = shady.brother[k];
        if (!shady_is_brother(m)) continue;
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        const uint32_t mind = psx_mod_read_word(m);
        if ((r->saved & (1u << k)) && state != 2 && state != 3)
            psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x180000u);
        /* Only the leader's can sink: hold ours above the line at 0x80082C3C. */
        if (shady.copy && state == 1 && in_ram(mind)) {
            const int32_t low = (int16_t)rd16(mind + 0xE) - 0x2F0;
            if (rd(m + 0x14) < low) psx_mod_write_word(m + 0x14, (uint32_t)low);
        }
    }
    if (shady.copy) psx_mod_write_byte(ai + 0x48, 0);
    if (r->saved != full) shady.round_since = 0;
    const int mine = r->saved == full && shady_claim(SH_LAST_BROTHER, &shady.round_since, 1);
    if (!mine && psx_mod_read_byte(ai + 0x47) >= r->goal) {
        shady.held = 1;
        psx_mod_write_byte(ai + 0x47, (uint8_t)(r->goal - 1));
    } else if (mine && shady.held) {
        shady.held = 0;
        psx_mod_write_byte(ai + 0x47, r->goal);
    }
}

/* ---- the hippo ---- */

static uint32_t shady_path(void) {
    const uint32_t ai = shady_ai(SH_HIPPO), path = in_ram(ai) ? psx_mod_read_word(ai + 0x5C) : 0;
    return in_ram(path) && rd16(path) == 151 ? path : 0;
}

static int shady_idle(uint8_t state) { return state == 0 || state == 1 || state == 7; }

static void shady_hippo_sample(void) {
    ShadyHippo* h = &shady.room.hippo;
    const uint32_t m = shady_moby(SH_HIPPO), ai = shady_ai(SH_HIPPO), path = shady_path();
    if (!path) return;
    for (uint32_t c = 0; c < 3; ++c) h->pos[c] = rd(m + 12 + 4 * c);
    for (uint32_t b = 0; b < 4; ++b) h->turn[b] = psx_mod_read_byte(m + 0x44 + b);
    for (uint32_t b = 0; b < 5; ++b) h->anim[b] = psx_mod_read_byte(m + 0x3C + b);
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    if (state != h->state) shady.dirty = 1;
    h->state = state;
    h->step = psx_mod_read_byte(m + 0x49);
    h->zone = psx_mod_read_byte(m + 0x52);
    h->line = psx_mod_read_byte(ai + 2);
    h->node = (int16_t)rd16(path + 2);
    h->wall = (int16_t)psx_mod_read_word(ai + 0x38);
}

/* The berries on the ground, newest first (0x8007CA0C). */
static int shady_berries(uint32_t out[SH_BERRIES]) {
    const uint32_t bush = shady_ai(0);
    int n = 0;
    if (!in_ram(bush)) return 0;
    for (uint32_t m = psx_mod_read_word(bush + 8); in_ram(m) && n < SH_BERRIES;) {
        const uint32_t mind = psx_mod_read_word(m);
        if (gone_byte(m) || moby_type(m) != SH_BERRY || !in_ram(mind)) break;
        if (psx_mod_read_byte(m + 0x48) != 0x63) out[n++] = m;
        m = psx_mod_read_word(mind + 0x14);
    }
    return n;
}

static uint32_t shady_plant(const int32_t pos[3], const int32_t speed[4]) {
    const uint32_t spawn = psx_mod_read_word(W_SHADY_SPAWN), slot = psx_mod_read_word(W_SPAWN_NEXT),
                   limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!g_cpu || !in_ram(spawn) || !in_ram(slot) || !in_ram(limit) || slot >= limit - W_MOBY) return 0;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = SH_BERRY;
    g_cpu->a1 = shady_moby(0);
    g_mp_api->call(g_cpu, spawn);
    const uint32_t m = g_cpu->v0;
    *g_cpu = saved;
    const uint32_t mind = in_ram(m) ? psx_mod_read_word(m) : 0;
    if (!in_ram(mind)) return 0;
    uint32_t to[3];
    memcpy(to, pos, sizeof to);
    for (uint32_t c = 0; c < 4; ++c) psx_mod_write_word(mind + 4 * c, speed ? (uint32_t)speed[c] : 0);
    moby_place(m, to, psx_mod_read_word(m + 0x44));
    psx_mod_write_byte(m + 0x4A, 0xFF);
    return m;
}

/* Berries move and stop on the leader's client, where the hippo eats them. The
 * others tell it what they shook loose and lay out the same ones. */
static void shady_berries_tick(int leader) {
    ShadyRoom* r = &shady.room;
    uint32_t now[SH_BERRIES];
    unsigned born[SH_BERRIES];
    const int n = shady_berries(now);
    for (int k = 0; k < n; ++k) {
        born[k] = 0;
        for (int j = 0; j < SH_BERRIES; ++j) if (shady.berry[j] == now[k]) born[k] = shady.born[j];
        if (born[k]) continue;
        born[k] = g_frame ? g_frame : 1;
        int planted = 0;
        for (int j = 0; j < SH_BERRIES; ++j) if (shady.planted[j] == now[k]) { planted = 1; shady.planted[j] = 0; }
        if (planted || leader < 0) continue;
        ShadyBerry* o = &r->offer[r->offers++ % SH_OFFERS];
        const uint32_t mind = psx_mod_read_word(now[k]);
        for (uint32_t c = 0; c < 3; ++c) o->pos[c] = rd(now[k] + 12 + 4 * c);
        for (uint32_t c = 0; c < 4; ++c) o->speed[c] = rd(mind + 4 * c);
        shady.dirty = 1;
    }
    memset(shady.berry, 0, sizeof shady.berry);
    for (int k = 0; k < n; ++k) { shady.berry[k] = now[k]; shady.born[k] = born[k]; }
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!shady_here(slot)) { shady.known[slot] = 0; continue; }
        const ShadyRoom* p = &shady.peer[slot];
        uint8_t fresh = shady.known[slot] ? (uint8_t)(p->offers - shady.offered[slot]) : 0;
        if (fresh > SH_OFFERS) fresh = SH_OFFERS;
        for (; fresh && leader < 0; --fresh) {
            const ShadyBerry* o = &p->offer[(uint8_t)(p->offers - fresh) % SH_OFFERS];
            shady_plant(o->pos, o->speed);
        }
        shady.offered[slot] = p->offers;
        shady.known[slot] = 1;
    }
    if (leader < 0) {
        r->berries = (uint8_t)n;
        for (int k = 0; k < n; ++k) for (uint32_t c = 0; c < 3; ++c) r->berry[k][c] = rd(now[k] + 12 + 4 * c);
        return;
    }
    const ShadyRoom* p = &shady.peer[leader];
    const int want = p->berries < SH_BERRIES ? p->berries : SH_BERRIES;
    unsigned used = 0;
    for (int j = 0; j < want; ++j) {
        int best = -1;
        int64_t near = 0;
        for (int k = 0; k < n; ++k) {
            if (used & (1u << k)) continue;
            int64_t sum = 0;
            for (uint32_t c = 0; c < 3; ++c) {
                const int64_t d = (int64_t)rd(now[k] + 12 + 4 * c) - p->berry[j][c];
                sum += d * d;
            }
            if (best < 0 || sum < near) { best = k; near = sum; }
        }
        if (best < 0) {           /* one we do not have */
            int slot = -1;
            for (int k = 0; k < SH_BERRIES; ++k) {
                if (!shady.planted[k]) { if (slot < 0) slot = k; }
                else if (gone_byte(shady.planted[k]) || moby_type(shady.planted[k]) != SH_BERRY) shady.planted[k] = 0;
                else { slot = -2; break; } /* not on the list yet */
            }
            if (slot >= 0) shady.planted[slot] = shady_plant(p->berry[j], NULL);
            break;
        }
        used |= 1u << best;
        const uint32_t m = now[best];
        if (g_frame - born[best] < 60 && psx_mod_read_byte(m + 0x48) == 3 && rd(psx_mod_read_word(m)) != 0) continue;
        psx_mod_write_byte(m + 0x48, 0x34); /* our hippo leaves it alone */
        if (near > 16) {
            uint32_t to[3];
            memcpy(to, p->berry[j], sizeof to);
            moby_place(m, to, psx_mod_read_word(m + 0x44));
        }
    }
    for (int k = 0; k < n; ++k)   /* eaten, or never reached the leader */
        if (!(used & (1u << k)) && g_frame - born[k] > 90) psx_mod_write_byte(now[k] + 0x48, 0x63);
}

/* The hippo becomes ours where the last leader had it. */
static void shady_hippo_adopt(void) {
    const ShadyHippo* h = &shady.room.hippo;
    const uint32_t m = shady_moby(SH_HIPPO), ai = shady_ai(SH_HIPPO), path = shady_path();
    shady.follow = 0;
    shady.orphan = 0;
    shady.nearer = 0;
    shady.room.heir = 0;
    shady.room.leads |= SH_LEAD_HIPPO;
    shady.dirty = 1;
    if (!path || h->node < 0 || h->node >= 151) return;
    uint32_t pos[3];
    memcpy(pos, h->pos, sizeof pos);
    uint8_t state = h->state;
    if (state == 0x3D || state == 0x3F) state = 0x3F; /* stands on its node */
    else if ((state >= 2 && state <= 4) || state == 0x37 || state == 0x3C || state == 0x0B) {
        if (state >= 2 && state <= 4) {               /* finish the jump */
            for (uint32_t c = 0; c < 3; ++c) pos[c] = psx_mod_read_word(path + 0xC + 16u * (uint32_t)h->node + 4 * c);
            pos[2] += (uint32_t)(int16_t)rd16(m + 0x38);
        }
        state = 0x3C;
    } else state = 0;
    wr16(path + 2, (uint16_t)h->node);
    wr16(path + 0xA, 1);
    for (uint32_t b = 0; b < 4; ++b) psx_mod_write_byte(m + 0x44 + b, h->turn[b]);
    psx_mod_write_byte(m + 0x52, h->zone);
    moby_place(m, pos, psx_mod_read_word(m + 0x44));
    psx_mod_write_word(ai + 0x38, (uint32_t)(int32_t)h->wall);
    psx_mod_write_word(ai + 0x3C, 0);
    wr16(ai + 0x40, 0x28);
    wr16(ai + 0x42, 0);
    wr16(ai + 0x8A, 0x70);
    psx_mod_write_byte(ai + 2, h->line);
    psx_mod_write_byte(m + 0x48, state);
    psx_mod_write_byte(m + 0x49, state == 0x3C ? (h->step >= 0x47 && h->step <= 0x49 ? 0x49 : 0x46) : 0);
    moby_anim(m, state == 0x3C ? 5 : 0);
    uint32_t berry[SH_BERRIES];
    for (int k = shady_berries(berry); k-- > 0;) if (psx_mod_read_byte(berry[k] + 0x48) == 0x34) psx_mod_write_byte(berry[k] + 0x48, 0x33);
}

static void shady_hippo_show(const ShadyHippo* h) {
    const uint32_t m = shady_moby(SH_HIPPO), ai = shady_ai(SH_HIPPO), path = shady_path();
    if (!path || h->node < 0 || h->node >= 151) return;
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    if (!shady.follow || (int16_t)rd16(path + 2) != h->node) {
        psx_mod_write_byte(ai + 2, h->line);
        psx_mod_write_byte(ai + 5, 0);  /* it calls the leader over, not us */
    }
    shady.follow = 1;
    wr16(path + 2, (uint16_t)h->node);
    psx_mod_write_word(ai + 0x38, (uint32_t)(int32_t)h->wall);
    psx_mod_write_word(ai + 0x3C, 0);
    psx_mod_write_byte(m + 0x4A, 0xFF);
    if (state == 1) return;       /* it is talking to us */
    uint32_t to[3];
    int64_t far = 0;
    for (uint32_t c = 0; c < 3; ++c) {
        const int64_t d = (int64_t)h->pos[c] - rd(m + 12 + 4 * c);
        far += d * d;
    }
    for (uint32_t c = 0; c < 3; ++c) {
        const int32_t at = rd(m + 12 + 4 * c);
        to[c] = (uint32_t)(far > 1500LL * 1500 ? h->pos[c] : at + (h->pos[c] - at) / 2);
    }
    const int idle = shady_idle(h->state);
    /* While it waits our own runs too, so that anyone can talk to it. */
    if (idle) {
        if (!shady_idle(state)) { psx_mod_write_byte(m + 0x48, 0); moby_anim(m, 0); }
    } else {
        psx_mod_write_byte(m + 0x48, W_STATE_COPY);
        psx_mod_write_byte(m + 0x46, h->turn[2]);
        /* 0x72 blends into a new one; after that it plays here on its own. */
        if (psx_mod_read_byte(m + 0x3D) != h->anim[1]) moby_anim(m, h->anim[1]);
    }
    psx_mod_write_byte(m + 0x52, h->zone);
    if (far > 4 || !idle) moby_place(m, to, psx_mod_read_word(m + 0x44));
}

static void shady_hippo_tick(void) {
    ShadyRoom* r = &shady.room;
    const int me = spyro_mp_net_my_slot();
    int leader = -1;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (shady_here(slot) && (shady.peer[slot].leads & SH_LEAD_HIPPO) &&
            (leader < 0 || shady.peer[slot].hippo.node > shady.peer[leader].hippo.node)) leader = slot;
    if ((r->leads & SH_LEAD_HIPPO) && leader >= 0) {
        /* Two claims: the one further along stays, then the lower slot. */
        const int16_t theirs = shady.peer[leader].hippo.node;
        if (theirs > r->hippo.node || (theirs == r->hippo.node && leader < me)) {
            r->leads &= (uint8_t)~SH_LEAD_HIPPO;
            shady.dirty = 1;
        } else leader = -1;
    }
    if (leader >= 0) {
        shady.orphan = 0;
        r->heir = 0;
        r->hippo = shady.peer[leader].hippo;
        shady_hippo_show(&r->hippo);
        shady_berries_tick(leader);
        return;
    }
    if (!(r->leads & SH_LEAD_HIPPO)) {
        int heir = 0, others = 0;
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
            if (!shady_here(slot)) continue;
            others = 1;
            if (shady.peer[slot].heir == me + 1) heir = 1;
        }
        if (!shady.orphan) shady.orphan = g_frame ? g_frame : 1;
        int nearest = 1;
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
            if (shady_here(slot) && shady.far[slot] >= 0 && (shady.far[slot] < shady.far[me] ||
                (shady.far[slot] == shady.far[me] && slot < me))) nearest = 0;
        const unsigned age = g_frame - shady.orphan;
        /* Our own is as the level loaded it if we never saw anyone's. */
        if (!heir && age < (!others ? 30u : nearest ? 45u : 120u)) {
            if (shady.follow) shady_hippo_show(&r->hippo);
            return;
        }
        if (!shady.follow && r->hippo.node <= 0) {
            r->leads |= SH_LEAD_HIPPO;
            r->heir = 0;
            shady.orphan = 0;
            shady.dirty = 1;
        } else shady_hippo_adopt();
    }
    shady_hippo_sample();
    shady_berries_tick(-1);
    /* It only goes on with a player beside it (0x8007FF0C): hand it over to
     * whoever stayed when we walk away. */
    const uint8_t state = r->hippo.state;
    int best = -1;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (shady_here(slot) && shady.far[slot] >= 0 && (best < 0 || shady.far[slot] < shady.far[best])) best = slot;
    const uint32_t ai = shady_ai(SH_HIPPO);
    if (best >= 0 && (state == 0 || state == 7 || state == 0x3D) && !psx_mod_read_word(ai + 0x3C) &&
        shady.far[me] > 5000LL * 5000 && shady.far[best] * 3 < shady.far[me]) {
        if (++shady.nearer > 30) {
            shady.nearer = 0;
            r->leads &= (uint8_t)~SH_LEAD_HIPPO;
            r->heir = (uint8_t)(best + 1);
            shady.dirty = 1;
            shady_hippo_show(&r->hippo);
        }
    } else shady.nearer = 0;
}

/* It runs through these. State 2 waits for its shove (0x80082554), then they
 * break into pieces. */
static void shady_walls_tick(void) {
    ShadyRoom* r = &shady.room;
    for (int j = 0; j < SH_WALLS; ++j) {
        const uint32_t wall = shady_moby(shady_wall[j]), post = shady_moby(shady_post[j]);
        const uint8_t bit = (uint8_t)(1u << j);
        if (gone_byte(wall) || psx_mod_read_byte(wall + 0x48) == 0x63) {
            if (!(r->walls & bit)) { r->walls |= bit; shady.dirty = 1; }
        }
        if (!(r->walls & bit) || (gone_byte(wall) && gone_byte(post))) { shady.broke[j] = 0; continue; }
        if (!shady.broke[j]) shady.broke[j] = g_frame ? g_frame : 1;
        if (!shady.loaded || g_frame - shady.broke[j] > 60) {
            moby_hide(shady_wall[j]);
            moby_hide(shady_post[j]);
            continue;
        }
        if (!gone_byte(post) && !psx_mod_read_byte(post + 0x48)) psx_mod_write_byte(post + 0x48, 1);
        if (!gone_byte(wall) && psx_mod_read_byte(wall + 0x48) < 0x63) {
            psx_mod_write_byte(wall + 0x48, 2);
            psx_mod_write_byte(wall + 0x49, 0x63);
        }
    }
}

/* A streamed thrower can skip the release of the rock it holds here: let that
 * one crumble, as at 0x8007BF70. */
static void shady_rocks_tick(void) {
    for (int j = 0; j < 5; ++j) {
        const uint32_t m = shady_moby(shady_thrower[j]), ai = g_ai_ptr[shady_thrower[j]];
        const uint32_t rock = gone_byte(m) || !in_ram(ai) ? 0 : psx_mod_read_word(ai + 0x14), old = shady.rock[j];
        if (old && old != rock && in_ram(old) && !gone_byte(old) && moby_type(old) == SH_ROCK &&
            psx_mod_read_byte(old + 0x3A) == shady_thrower[j] && psx_mod_read_byte(old + 0x48) < 0x3C)
            psx_mod_write_byte(old + 0x48, 0x3D);
        shady.rock[j] = in_ram(rock) ? rock : 0;
    }
}

/* ---- results ---- */

/* An orb someone else won. Once we have it our NPC moves on to the next line.
 * If its winner left before the line that hands it over, 0x8003A0D8 gives it
 * to whoever talks. */
static void shady_orbs_tick(void) {
    const uint8_t won = shady.room.facts & (SH_WON_LAMPS | SH_WON_ROUND | SH_WON_AGAIN);
    const uint8_t flags = psx_mod_read_byte(W_LEVEL_FLAGS), given = psx_mod_read_byte(W_LEVEL_FLAGS_GIVEN);
    if (won & ~flags) psx_mod_write_byte(W_LEVEL_FLAGS, flags | won);
    const uint32_t b = shady_ai(SH_BRUNO), g = shady_ai(SH_GRUNDY);
    if (!in_ram(b) || !in_ram(g) || !won) return;
    const uint8_t next = won & psx_mod_read_byte(W_SHADY_ORBS) & ~given;
    uint8_t done = 0;
    /* +5 is 2 while they are about to thank us. */
    if ((next & SH_WON_LAMPS) && !shady_byte(SH_BRUNO, 0x48) && psx_mod_read_byte(b + 5) != 2) {
        psx_mod_write_byte(b + 2, 5);
        psx_mod_write_byte(b + 5, 0);
        done |= SH_WON_LAMPS;
    }
    if ((won & SH_WON_ROUND) && !shady.active && shady_byte(SH_GRUNDY, 0x48) < 1) {
        const uint8_t stage = psx_mod_read_byte(g + 0x3E);
        if (stage < 4) {
            psx_mod_write_byte(g + 0x3E, 4);
            psx_mod_write_byte(g + 5, 0);
        }
        if ((next & SH_WON_ROUND) && psx_mod_read_byte(g + 5) != 2) {
            psx_mod_write_byte(g + 0x3E, 5);
            psx_mod_write_byte(g + 2, 2);
            psx_mod_write_byte(g + 5, 0xFF);
            done |= SH_WON_ROUND;
        }
    }
    if (done) psx_mod_write_byte(W_LEVEL_FLAGS_GIVEN, given | done);
}

static void shady_face_tick(void) {
    static const uint8_t npc[2] = {SH_BRUNO, SH_GRUNDY};
    static uint8_t seen[2];
    ShadyRoom* r = &shady.room;
    for (int k = 0; k < 2; ++k) {
        const uint32_t m = shady_moby(npc[k]);
        const uint8_t bit = (uint8_t)(1u << k);
        const int now = psx_mod_read_byte(m + 0x48) == 2;
        if (!now && (shady.talking & bit)) {
            r->face[k] = psx_mod_read_byte(m + 0x46);
            ++r->faces[k];
            shady.dirty = 1;
        }
        shady.talking = (uint8_t)(now ? shady.talking | bit : shady.talking & ~bit);
        if (!shady.loaded) seen[k] = 0;
        if (!r->faces[k] || seen[k] == r->faces[k] || now || psx_mod_read_byte(m + 0x48) > 1 || (k && shady.active)) continue;
        seen[k] = r->faces[k];
        if (psx_mod_read_byte(m + 0x46) == r->face[k]) continue;
        uint32_t pos[3];
        for (uint32_t c = 0; c < 3; ++c) pos[c] = psx_mod_read_word(m + 12 + 4 * c);
        psx_mod_write_byte(m + 0x46, r->face[k]);
        moby_place(m, pos, psx_mod_read_word(m + 0x44));
    }
}

/* ---- network ---- */

static void shady_sample(void) {
    const uint8_t facts = shady.room.facts, leads = shady.room.leads;
    shady.room.facts |= psx_mod_read_byte(W_LEVEL_FLAGS) & (SH_WON_LAMPS | SH_WON_ROUND | SH_WON_AGAIN);
    shady_thieves_sample();
    shady_round_sample();
    if (facts != shady.room.facts || leads != shady.room.leads) shady.dirty = 1;
}

static void shady_send(void) {
    shady.room.tag = 'V';
    shady.room.level = W_SHADY;
    if (spyro_mp_net_send_msg(&shady.room, sizeof shady.room)) shady.dirty = 0;
}

/* Reading a dialogue: the orb is won on the very tick its line starts. */
static void shady_idle_send(void) {
    if (!shady_active() || !shady.loaded || shady.base != g_base) return;
    shady_sample();
    if (shady.dirty || g_frame % 15 == 0) shady_send();
}

/* The level is being loaded again. With someone else here the challenges go on
 * as they are; alone they go back to the native checkpoint. */
static void shady_reload(void) {
    if (shady.reload) return;
    shady.reload = 1;
    ShadyRoom* r = &shady.room;
    if (r->leads & SH_LEAD_ROUND) ++r->drops;
    r->leads = 0;
    r->heir = 0;
    r->berries = 0;
    if (r->tag) spyro_mp_net_send_msg(r, sizeof *r);
}

static void shady_receive(const uint8_t* msg, int from) {
    ShadyRoom in, *r = &shady.room;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    r->facts |= in.facts & (SH_WON_LAMPS | SH_WON_ROUND | SH_WON_AGAIN | SH_HUNT);
    r->thieves |= in.thieves & 7;
    r->walls |= in.walls & 31;
    if ((in.leads & SH_IN_ROUND) || in.saved) {
        const int8_t newer = (int8_t)(in.attempt - r->attempt);
        if (!newer) r->saved |= in.saved;
        else if (newer > 0 && !shady.active) { r->attempt = in.attempt; r->saved = in.saved; }
        else if (newer > 0 && shady.copy && (in.leads & SH_LEAD_ROUND)) shady_round_stop(shady.before);
    }
    for (int k = 0; k < 2; ++k) if ((int8_t)(in.faces[k] - r->faces[k]) > 0) {
        r->faces[k] = in.faces[k];
        r->face[k] = in.face[k];
    }
    shady.peer[from] = in;
    shady.heard[from] = g_frame ? g_frame : 1;
}

/* We left the room: what we showed of the others goes back to normal. */
static void shady_leave(void) {
    if (shady.loaded && !shady.reload && g_cpu && shady.base == psx_mod_read_word(W_MOBYS_PTR) &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_SHADY && psx_mod_read_word(W_LEVEL_TICK) >= shady.tick) {
        const uint32_t base = g_base;
        g_base = shady.base;
        if (shady.active) {
            const uint32_t ai = shady_ai(SH_GRUNDY);
            /* Alone from here on, it is a native round. */
            if (shady.held) psx_mod_write_byte(ai + 0x47, shady.room.goal);
        }
        if (shady.follow) shady_hippo_adopt();
        g_base = base;
    }
    memset(&shady, 0, sizeof shady);
}

static void shady_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    const unsigned mine = 1u << me->slot;
    shady.present = mine;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_SHADY) shady.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(shady.present & (1u << slot))) shady.heard[slot] = 0;
    shady.arena = 0;
    memset(shady.far, 0xFF, sizeof shady.far);
    for (int i = -1; i < n; ++i) {
        int32_t at[3];
        if (i >= 0 && (peers[i].cur.level != W_SHADY || peers[i].cur.game_state == 3)) continue;
        for (uint32_t c = 0; c < 3; ++c) {
            at[c] = rd(W_SPYRO_ADDR + 4 * c);
            if (i >= 0) memcpy(&at[c], peers[i].cur.block + 4 * c, 4);
        }
        const int slot = i < 0 ? me->slot : peers[i].slot;
        const int64_t dx = at[0] - 39383, dy = at[1] - 90000, reach = shady.active ? SH_ARENA + 4000 : SH_ARENA;
        if (dx * dx + dy * dy < reach * reach) shady.arena |= (uint16_t)(1u << slot);
        shady.far[slot] = 0;
        for (int c = 0; c < 3; ++c) {
            const int64_t d = (int64_t)at[c] - (shady.loaded ? shady.room.hippo.pos[c] : 0);
            shady.far[slot] += d * d;
        }
    }
    if (shady.present != mine) shady.shared = 1;
    if (shady.reload || shady.base != g_base || tick < shady.tick) {
        const int alone = !shady_company();
        shady.reload = shady.loaded = shady.active = shady.copy = shady.held = shady.follow = 0;
        shady.talking = shady.spawned = shady.nearer = 0;
        shady.lamps_since = shady.round_since = shady.widowed = shady.orphan = 0;
        memset(shady.fled, 0, sizeof shady.fled);
        memset(shady.hit, 0, sizeof shady.hit);
        memset(shady.broke, 0, sizeof shady.broke);
        memset(shady.brother, 0, sizeof shady.brother);
        memset(shady.berry, 0, sizeof shady.berry);
        memset(shady.planted, 0, sizeof shady.planted);
        memset(shady.rock, 0, sizeof shady.rock);
        shady.base = g_base;
        shady.room.leads = 0;
        if (alone) {              /* the native checkpoint decides */
            const uint8_t attempt = shady.room.attempt, offers = shady.room.offers, drops = shady.room.drops;
            memset(&shady.room, 0, sizeof shady.room);
            shady.room.attempt = attempt;
            shady.room.offers = offers;
            shady.room.drops = drops;
        }
    }
    shady.tick = tick;
    if (tick < 5) return;
    shady_sample();
    shady_rocks_tick();
    if (shady_company() || shady.shared) {
        shady_lamps_tick();
        shady_round_tick();
        shady_walls_tick();
        shady_orbs_tick();
        shady_face_tick();
    } else shady_walls_tick();
    shady_hippo_tick();
    shady.loaded = 1;
    const uint8_t s = shady.room.hippo.state;
    const int busy = (shady.room.leads & SH_LEAD_HIPPO) && (!shady_idle(s) || shady.room.berries);
    if (n && (shady.dirty || g_frame % (busy ? 3 : 20) == 0)) shady_send();
}

/* The rock a thrower holds (+0x14) was spawned by each client. */
static uint32_t shady_ai_len(int i, uint32_t m, uint32_t type, uint32_t len) {
    (void)i;
    (void)m;
    return type == 0x14C && len > 0x14 ? 0x14 : len;
}

static int shady_awarded(void) { return psx_mod_read_byte(W_SHADY_ORBS) || psx_mod_read_byte(W_TALISMANS + 16); }

static void shady_on_leave(unsigned why) {
    (void)why;
    shady_leave();
}

static void shady_paused(uint32_t state) {
    if (state == 1 || state == 4) shady_idle_send();
}

static int shady_on_receive(const Packet* p) {
    if (!room_packet(p, W_SHADY, sizeof(ShadyRoom))) return 0;
    if (shady_active()) shady_receive(p->msg, p->from);
    return 1;
}

static void shady_on_tick(const Tick* t) {
    if (shady_active()) shady_tick(t->me, t->peers, t->n_peers);
}

const LevelModule shady_level = {
    .id = W_SHADY,
    .leave = shady_on_leave,
    .paused = shady_paused,
    .receive = shady_on_receive,
    .tick = shady_on_tick,
    .awarded = shady_awarded,
    .reload = shady_reload,
    .ai_len = shady_ai_len,
    .local_actor = shady_local,
};
