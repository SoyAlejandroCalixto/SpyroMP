/* Robotica Farms. The farmers zap, film and talk to the local Spyro, so they run
 * locally. This message carries what they look at: the obstacles broken on the
 * tractor's path, the crow bugs that are down and the whirlwinds. The scene of
 * each orb is for whoever ends it. The bomb and seed dispensers keep a pointer to
 * what they spawned, so each client runs its own. A bomb that a player charges is
 * launched for everyone, and so is the one left when its robot falls. The
 * seeds are in actors/balls.c. The seesaws
 * also run on every client, each with the weight of everybody who stands on them. */
#include "levels.h"

enum { RF_APPLEBEE = 48, RF_BARLEYCORN = 49, RF_JOHN = 50, RF_BUG = 4, RF_BUGS = 4, RF_BLOCKS = 8, RF_ROBOTS = 6, RF_WHIRL = 36, RF_SEESAW = 32, RF_SEESAWS = 4 };
enum { RF_LIGHT = 1, RF_PATH = 2, RF_CROWS = 4,   /* as in the level's flags; also in `leads` */
       RF_WHIRLS = 8, RF_BUGS_OVER = 16 };        /* facts: whirlwinds on; the bugs are gone for good */
#define W_ROBO_ORBS   (W_LEVEL_ORBS + 25)
#define W_ROBO_SCORE  0x80066FECu    /* crow bugs down */
#define W_SPYRO_FLOOR 0x8006A134u    /* the moby Spyro stands on */
#define RF_BOMB       0x256u
#define RF_DISPENSER  0x25Au
#define RF_CHARGED    0xB4u          /* AI +0x10 of a bomb the local Spyro has just charged (0x8007C3C0) */
#define RF_KNOWN      0xB5u          /* the same, already announced or copied; nothing reads it in state 4 */
#define RF_RETURN     0x708u         /* a crow bug comes back when this runs out (AI +0x34) */

typedef struct {
    uint8_t tag, level;
    uint8_t facts, leads;
    uint8_t blocks, robots;          /* obstacles broken, robots down */
    uint8_t bug[RF_BUGS];            /* goes up when it falls and when it returns: odd while it is down */
    uint8_t rest, spent;             /* bombs left on the dispensers of fallen robots; those already used */
    uint8_t ride;                    /* seesaw under us + 1; 0x80: our game is stopped */
    uint8_t kicks, kick_from;        /* bombs we have charged; robot of the last one, 0xFF if it was rolling */
    uint8_t spare;
    int32_t kick[5];                 /* where it was, and its speed */
    int32_t spin, angle;             /* of the seesaw we ride (AI +0 and +4) */
} RoboRoom;
#define RF_COMPARED offsetof(RoboRoom, spin)   /* what follows changes on every tick */

static struct {
    RoboRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint32_t base, tick;
    unsigned present;
    uint8_t loaded, reload, dirty;
    uint8_t down[RF_BUGS];           /* on the last tick */
    unsigned hit[RF_BUGS], block_hit[RF_BLOCKS];   /* since when we replay someone's hit */
    unsigned struck[2], since[2];    /* path and crows: our last hit; since when nobody claims the end */
    unsigned launched[RF_ROBOTS], alone[RF_ROBOTS];   /* our last launch; since when only others have a bomb left */
    uint8_t had;                     /* bombs left, on the last tick */
    int32_t fix[RF_SEESAWS];         /* turn still missing to match who leads the seesaw */
} robo;

static const uint8_t robo_block[RF_BLOCKS] = {52, 59, 61, 210, 211, 212, 213, 214};
static const uint8_t robo_robot[RF_ROBOTS] = {8, 11, 14, 17, 22, 26};

static uint32_t robo_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static uint32_t robo_ai(int i) { return psx_mod_read_word(robo_moby(i)); }

static uint8_t robo_state(int i) { return psx_mod_read_byte(robo_moby(i) + 0x48); }

static int robo_active(void) {
    return g_base && g_level == W_ROBOTICA && g_count == 248 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_ROBOTICA && spyro_mp_net_my_slot() >= 0;
}

static int robo_local(int i, uint32_t type) {
    (void)i;
    /* Farmers, obstacles, whirlwinds, dispensers and what they spawn. */
    return type == 0x10D || type == 0x281 || type == 0x282 || type == 0x400 ||
           type == 0x25A || type == 0x256 || type == 0x279 || type == 0x27A;
}

static int robo_here(int slot) {
    return slot != spyro_mp_net_my_slot() && (robo.present & (1u << slot)) && robo.heard[slot] &&
           g_frame - robo.heard[slot] < 360;
}

static int robo_company(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (robo_here(slot)) return 1;
    return 0;
}

static int robo_other(uint8_t bit) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (robo_here(slot) && (robo.peer[slot].leads & bit)) return slot;
    return -1;
}

static int robo_bug_down(int j) {
    const uint8_t state = robo_state(RF_BUG + j);
    return state == 5 || state == 0x5F || state == 0x63 || state >= 0xFD;
}

/* No snapshots of a bug that is down or has a hit pending (+0x18), which the copy
 * would take as its own. A robot stands still and kicks the bombs of its own
 * client, so only its fall is shared. */
static int robo_held(int i) {
    if (!robo_active()) return 0;
    if (i >= RF_BUG && i < RF_BUG + RF_BUGS)
        return robo_bug_down(i - RF_BUG) || (robo.base == g_base && (robo.room.bug[i - RF_BUG] & 1)) ||
               (psx_mod_read_word(robo_moby(i) + 0x18) & 0x30000u);
    if (i >= RF_SEESAW && i < RF_SEESAW + RF_SEESAWS) return 1;
    return i < g_count && moby_type(robo_moby(i)) == 0x174u;
}

static void robo_strike(int i, uint32_t damage) {
    const uint32_t m = robo_moby(i);
    if (!psx_mod_read_byte(m + 0x51)) psx_mod_write_byte(m + 0x51, 0x80);    /* 0: away from our Spyro */
    psx_mod_write_byte(m + 0x4A, 0xFF);                                       /* at any distance */
    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | damage);
}

/* The dispenser of robot k (its AI +0), or -1. */
static int robo_dispenser(int k) {
    const uint32_t ai = g_ai_ptr[robo_robot[k]], own = in_ram(ai) ? psx_mod_read_word(ai) : UINT32_MAX;
    return own < (uint32_t)g_count && moby_type(robo_moby((int)own)) == RF_DISPENSER && in_ram(robo_ai((int)own)) ? (int)own : -1;
}

static int robo_bomb_ok(uint32_t m) {
    return in_ram(m) && moby_type(m) == RF_BOMB && !gone_byte(m) && in_ram(psx_mod_read_word(m));
}

/* The bomb waiting on the dispenser of robot k, or 0. */
static uint32_t robo_resting(int k) {
    const int own = robo_dispenser(k);
    const uint32_t m = own < 0 ? 0 : psx_mod_read_word(robo_ai(own));
    return robo_bomb_ok(m) && psx_mod_read_byte(m + 0x48) < 2 ? m : 0;
}

/* Its robot fell and nothing else will come out. */
static int robo_stopped(int k) {
    const int own = robo_dispenser(k);
    return own >= 0 && ((robo.room.robots >> k) & 1) && robo_state(own) == 2;
}

/* A bomb as the dispenser makes it (0x8007CDB4). Only a linked one is its own. */
static uint32_t robo_bomb_new(int k, int linked) {
    const int own = robo_dispenser(k);
    if (own < 0) return 0;
    const uint32_t from = robo_moby(own), m = moby_spawn(RF_BOMB, from);
    if (!m) return 0;
    const uint32_t ai = psx_mod_read_word(m), z = psx_mod_read_word(from + 0x14) + 0x1D0u;
    psx_mod_write_byte(m + 0x53, psx_mod_read_byte(m + 0x53) | 0x80);
    psx_mod_write_word(m + 0x14, z);
    psx_mod_write_byte(m + 0x46, psx_mod_read_byte(from + 0x46));
    psx_mod_write_byte(m + 0x4C, 0x20);
    psx_mod_write_byte(m + 0x49, 2);
    psx_mod_write_word(ai + 8, z);
    psx_mod_write_word(ai + 0x0C, 0xFFF8u | (psx_mod_read_word(ai + 0x0C) & 0xFFFF0000u));
    psx_mod_write_word(ai + 0x10, 0x12Cu | (psx_mod_read_word(ai + 0x10) & 0xFFFF0000u));
    psx_mod_write_word(ai + 0x14, linked ? from : 0);
    if (linked) psx_mod_write_word(robo_ai(own), m);
    return m;
}

static uint32_t robo_dynamic_end(void) {
    const uint32_t end = psx_mod_read_word(W_SPAWN_LIMIT);
    return in_ram(end) && end > robo_moby(g_count) && end < robo_moby(g_count + 400) ? end : robo_moby(g_count);
}

/* A bomb our Spyro has just charged. */
static void robo_kick_sample(void) {
    const uint32_t end = robo_dynamic_end();
    for (uint32_t m = robo_moby(g_count); m < end && psx_mod_read_byte(m + 0x48) != 0xFF; m += W_MOBY) {
        if (!robo_bomb_ok(m) || psx_mod_read_byte(m + 0x48) != 4) continue;
        const uint32_t ai = psx_mod_read_word(m);
        if ((psx_mod_read_word(ai + 0x10) & 0xFFFF) != RF_CHARGED) continue;
        RoboRoom* r = &robo.room;
        psx_mod_write_word(ai + 0x10, (psx_mod_read_word(ai + 0x10) & 0xFFFF0000u) | RF_KNOWN);
        r->kick_from = 0xFF;
        for (int k = 0; k < RF_ROBOTS; ++k) {
            const int own = robo_dispenser(k);
            if (own < 0 || psx_mod_read_word(ai + 0x14) != robo_moby(own)) continue;
            r->kick_from = (uint8_t)k;
            robo.launched[k] = g_frame ? g_frame : 1;
        }
        for (int c = 0; c < 3; ++c) r->kick[c] = rd(m + 12 + 4 * (uint32_t)c);
        for (int c = 0; c < 2; ++c) r->kick[3 + c] = rd(ai + 4 * (uint32_t)c);
        ++r->kicks;
        robo.dirty = 1;
    }
}

/* Someone else charged one. Ours goes the same way: the one on the same
 * dispenser, or the nearest that rolls. Otherwise one appears for it. */
static void robo_kick(const RoboRoom* in) {
    const int k = in->kick_from;
    uint32_t m = 0;
    if (k < RF_ROBOTS) {
        if (robo.launched[k] && g_frame - robo.launched[k] < 90) return;          /* both of us charged it */
        if (robo_stopped(k) && (robo.room.spent >> k & 1)) return;
        /* Ours is already leaving, or takes our own hit on this tick. */
        const int own = robo_dispenser(k);
        const uint32_t held = own < 0 ? 0 : psx_mod_read_word(robo_ai(own));
        if (robo_bomb_ok(held) && (psx_mod_read_byte(held + 0x48) >= 4 || (psx_mod_read_word(held + 0x18) & 0x20000u))) return;
        robo.launched[k] = g_frame ? g_frame : 1;
        m = robo_resting(k);
    } else {
        int64_t best = (int64_t)1500 * 1500;
        const uint32_t end = robo_dynamic_end();
        for (uint32_t b = robo_moby(g_count); b < end && psx_mod_read_byte(b + 0x48) != 0xFF; b += W_MOBY) {
            if (!robo_bomb_ok(b) || psx_mod_read_byte(b + 0x48) < 2 || psx_mod_read_byte(b + 0x48) > 4) continue;
            const int64_t dx = rd(b + 12) - in->kick[0], dy = rd(b + 16) - in->kick[1];
            if (psx_mod_read_byte(b + 0x48) == 4 || (psx_mod_read_word(b + 0x18) & 0x20000u)) {
                if (dx * dx + dy * dy < (int64_t)600 * 600) return;
                continue;
            }
            if (dx * dx + dy * dy < best) { best = dx * dx + dy * dy; m = b; }
        }
    }
    if (!m) m = robo_bomb_new(k < RF_ROBOTS ? k : 0, 0);
    if (!m) return;
    const uint32_t ai = psx_mod_read_word(m);
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 12 + 4 * c, (uint32_t)in->kick[c]);
    psx_mod_write_word(ai, (uint32_t)in->kick[3]);
    psx_mod_write_word(ai + 4, (uint32_t)in->kick[4]);
    psx_mod_write_word(ai + 8, 0x80);
    psx_mod_write_word(ai + 0x0C, (psx_mod_read_word(ai + 0x0C) & 0xFFFFu) | 6u << 16);
    psx_mod_write_word(ai + 0x10, (psx_mod_read_word(ai + 0x10) & 0xFFFF0000u) | RF_KNOWN);
    psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_byte(m + 0x48, 4);
    relink_bucket(m);
    call_native(0x80050648u, m, 2, 0);               /* its sound */
}

/* The bomb a fallen robot left. If anyone has one everybody does, until someone uses it. */
static void robo_rest_tick(void) {
    RoboRoom* r = &robo.room;
    uint8_t rest = 0, theirs = 0;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (robo_here(slot)) theirs |= robo.peer[slot].rest;
    for (int k = 0; k < RF_ROBOTS; ++k) {
        const uint8_t bit = (uint8_t)(1u << k);
        if (!robo_stopped(k)) { robo.alone[k] = 0; continue; }
        const uint32_t m = robo_resting(k);
        if (m && (r->spent & bit)) {                 /* used while we were away */
            if (robo.launched[k] && g_frame - robo.launched[k] < 90) continue;
            psx_mod_write_word(robo_ai(robo_dispenser(k)), 0);
            call_native(W_DESPAWN_FN, m, 0, 0);
        } else if (m) rest |= bit;
        else if ((robo.had & bit) && !(r->spent & bit)) { r->spent |= bit; robo.dirty = 1; }
        if (m || !(theirs & bit) || (r->spent & bit)) { robo.alone[k] = 0; continue; }
        if (!robo.alone[k]) robo.alone[k] = g_frame ? g_frame : 1;
        if (g_frame - robo.alone[k] > 60 && !psx_mod_read_word(robo_ai(robo_dispenser(k)))) robo_bomb_new(k, 1);
    }
    robo.had = rest;
    if (r->rest != rest) { r->rest = rest; robo.dirty = 1; }
}

static int robo_seesaw(void) {
    for (int k = 0; k < RF_SEESAWS; ++k) if (psx_mod_read_word(W_SPYRO_FLOOR) == robo_moby(RF_SEESAW + k)) return k;
    return -1;
}

/* Who corrects the others' copy of a seesaw: the first player on it. */
static int robo_seesaw_lead(int k) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (slot == spyro_mp_net_my_slot() ? robo_seesaw() == k : robo_here(slot) && robo.peer[slot].ride == k + 1) return slot;
    return -1;
}

/* The native update (0x8007CF1C) turns one by the weight of the local Spyro, or
 * brings it back when he is not on it. This adds everyone else's weight. */
static void robo_seesaw_tick(const SpyroMpPeer* peers, int n) {
    for (int k = 0; k < RF_SEESAWS; ++k) {
        const uint32_t m = robo_moby(RF_SEESAW + k), ai = robo_ai(RF_SEESAW + k);
        if (!in_ram(ai)) continue;
        const uint32_t yaw = 2u * psx_mod_read_byte(m + 0x46);
        const int64_t c = (int16_t)rd16(0x80061C58u + yaw), s = (int16_t)rd16(0x80061BD8u + yaw);
        int riders = 0;
        int32_t spin = rd(ai);
        for (int i = 0; i < n; ++i) {
            int32_t at[2];
            const int slot = peers[i].slot;
            if (!robo_here(slot) || (robo.peer[slot].ride & 0x7F) != k + 1) continue;
            memcpy(at, peers[i].cur.block, sizeof at);
            const int64_t dx = rd(m + 12) - at[0], dy = rd(m + 16) - at[1];
            if (dx * dx + dy * dy > (int64_t)3000 * 3000) continue;
            spin += (int32_t)((c * dx + s * dy) >> 12);
            ++riders;
        }
        if (riders) {
            if (robo_seesaw() != k && (uint32_t)(spin - 0x40 + 0x400) < 0xC00u) spin -= 0x40;   /* it adds this when empty */
            psx_mod_write_word(ai, (uint32_t)spin);
        }
        const int32_t step = robo.fix[k] / 4;
        robo.fix[k] = riders ? robo.fix[k] - step : 0;
        if (!riders || !step) continue;
        int32_t angle = (int32_t)(psx_mod_read_word(ai + 4) << 8) >> 8;
        angle += step;
        if (angle > 0xC0000) angle = 0xC0000;
        if (angle < -0xC0000) angle = -0xC0000;
        psx_mod_write_word(ai + 4, (uint32_t)angle & 0xFFFFFFu);
    }
}

static void robo_sample(void) {
    RoboRoom* r = &robo.room;
    const RoboRoom before = *r;
    const uint8_t flags = psx_mod_read_byte(W_LEVEL_FLAGS);
    r->facts |= flags & (RF_PATH | RF_CROWS);
    if (robo_state(RF_WHIRL) == 1 || robo_state(RF_WHIRL + 1) == 1) r->facts |= RF_WHIRLS;
    for (int k = 0; k < RF_BLOCKS; ++k) {
        const uint8_t bit = (uint8_t)(1u << k);
        if ((r->blocks & bit) || !gone_byte(robo_moby(robo_block[k]))) continue;
        r->blocks |= bit;
        if (!robo.loaded) continue;                  /* broken before this load */
        robo.struck[0] = g_frame ? g_frame : 1;
        if (r->blocks == 0xFF && !(flags & RF_PATH)) r->leads |= RF_PATH;
    }
    for (int k = 0; k < RF_ROBOTS; ++k) if (robo_state(robo_robot[k]) >= 2) r->robots |= (uint8_t)(1u << k);
    int all = 1;
    for (int j = 0; j < RF_BUGS; ++j) {
        const uint8_t down = (uint8_t)robo_bug_down(j);
        if (robo_state(RF_BUG + j) == 0x5F || gone_byte(robo_moby(RF_BUG + j))) r->facts |= RF_BUGS_OVER;
        if (robo.loaded && down != robo.down[j] && down != (r->bug[j] & 1)) {
            ++r->bug[j];
            if (down) {
                robo.struck[1] = g_frame ? g_frame : 1;
                for (int o = 0; o < RF_BUGS; ++o) all &= r->bug[o] & 1;
                if (all && !(flags & RF_CROWS)) r->leads |= RF_CROWS;
            }
        }
        robo.down[j] = down;
    }
    r->leads &= (uint8_t)~r->facts;
    r->ride = (uint8_t)(robo_seesaw() + 1);
    if (robo.loaded) robo_kick_sample();
    if (memcmp(&before, r, RF_COMPARED)) robo.dirty = 1;
}

/* Whether our farmer may see challenge k (0 path, 1 crows) as done. Two last hits
 * at once, or their player left: a recent one sees the scene. Otherwise the orb
 * waits for whoever talks to the farmer. */
static int robo_ends(int k, int all) {
    const uint8_t bit = k ? RF_CROWS : RF_PATH;
    RoboRoom* r = &robo.room;
    const int me = spyro_mp_net_my_slot(), other = robo_other(bit);
    if (!all || (r->facts & bit)) {
        r->leads &= (uint8_t)~bit;
        robo.since[k] = 0;
        return (r->facts & bit) != 0;
    }
    if (!robo_company()) return 1;
    if (r->leads & bit) {
        if (other < 0 || other > me) return 1;
        r->leads &= (uint8_t)~bit;
        robo.dirty = 1;
    } else if (other >= 0) robo.since[k] = 0;
    else {
        if (!robo.since[k]) robo.since[k] = g_frame ? g_frame : 1;
        const unsigned age = g_frame - robo.since[k];
        if (robo.struck[k] && g_frame - robo.struck[k] < 240 && age > 20u + 15u * (unsigned)me) {
            r->leads |= bit;
            robo.dirty = 1;
        } else if (age > 400) {
            r->facts |= bit;
            robo.dirty = 1;
        }
    }
    return 0;
}

/* The orb is there for whoever talks to him (0x8003A0D8). */
static void robo_offer(int farmer, uint8_t bit) {
    const uint32_t ai = robo_ai(farmer);
    const uint8_t flags = psx_mod_read_byte(W_LEVEL_FLAGS);
    if (!(robo.room.facts & bit) || (flags & bit) || robo_state(farmer) || !in_ram(ai)) return;
    psx_mod_write_byte(W_LEVEL_FLAGS, flags | bit);
    psx_mod_write_byte(ai + 5, 0);
}

static void robo_path_tick(void) {
    RoboRoom* r = &robo.room;
    int broken = 0, falling = 0;
    for (int k = 0; k < RF_BLOCKS; ++k) {
        const int i = robo_block[k];
        const uint32_t m = robo_moby(i);
        if (!((r->blocks >> k) & 1)) continue;
        ++broken;
        if (gone_byte(m)) continue;
        if (!robo.block_hit[k]) robo.block_hit[k] = g_frame ? g_frame : 1;
        /* It breaks here too, unless we have just arrived. */
        if (robo.tick < 120 || g_frame - robo.block_hit[k] > 60) moby_hide(i);
        else {
            robo_strike(i, k < 2 ? 0x400000u : 0x40000u);
            ++falling;                               /* its next update adds it */
        }
    }
    /* Each one added 1 to this word, only where it broke. 8 brings Barleycorn's
     * scene (0x8007A228), and he leaves it at 9. */
    const int ends = robo_ends(0, broken == RF_BLOCKS);
    const uint32_t count = robo_ai(robo_block[0]);
    robo_offer(RF_BARLEYCORN, RF_PATH);
    if (!in_ram(count) || !in_ram(psx_mod_read_word(count))) return;
    if (broken == RF_BLOCKS) broken = psx_mod_read_byte(W_LEVEL_FLAGS) & RF_PATH ? 9 : ends && !falling ? 8 : 7;
    else broken -= falling;
    psx_mod_write_word(psx_mod_read_word(count), (uint32_t)broken);
}

static void robo_bugs_tick(void) {
    RoboRoom* r = &robo.room;
    unsigned n = 0, falling = 0;
    if (r->facts & RF_BUGS_OVER) {
        for (int j = 0; j < RF_BUGS; ++j) {
            const uint32_t m = robo_moby(RF_BUG + j);
            if (gone_byte(m)) continue;
            psx_mod_write_byte(m + 0x48, 0x5F);      /* its next update removes it */
            psx_mod_write_byte(m + 0x4A, 0xFF);
        }
        robo_offer(RF_APPLEBEE, RF_CROWS);
        return;
    }
    for (int j = 0; j < RF_BUGS; ++j) n += r->bug[j] & 1;
    for (int j = 0; j < RF_BUGS; ++j) {
        const uint32_t m = robo_moby(RF_BUG + j), ai = robo_ai(RF_BUG + j);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (!in_ram(ai)) continue;
        if (n == RF_BUGS && state == 0x63) psx_mod_write_word(ai + 0x34, RF_RETURN);   /* decided: they stay down */
        if ((r->bug[j] & 1) == robo_bug_down(j)) {
            if (state != 5) robo.hit[j] = 0;
            continue;
        }
        if (!(r->bug[j] & 1)) {                      /* it came back somewhere else */
            if (state == 0x63) psx_mod_write_word(ai + 0x34, 1);
            continue;
        }
        if (!robo.hit[j]) robo.hit[j] = g_frame ? g_frame : 1;
        if (g_frame - robo.hit[j] < 60) {
            robo_strike(RF_BUG + j, 0x10000u);
            ++falling;
        } else {                                     /* as 0x8007C108 leaves it */
            psx_mod_write_word(m + 0x18, 0);
            psx_mod_write_word(m + 0x14, psx_mod_read_word(m + 0x14) - 0x2800u);
            psx_mod_write_word(ai + 0x34, RF_RETURN);
            psx_mod_write_byte(m + 0x48, 0x63);
        }
    }
    psx_mod_write_word(W_ROBO_SCORE, n - falling);
    /* Applebee looks at the state of the four bugs in his list (0x8007A038).
     * With himself in it he never sees them all down. */
    const int ends = robo_ends(1, n == RF_BUGS);
    const uint32_t ai = robo_ai(RF_APPLEBEE);
    if (in_ram(ai)) psx_mod_write_word(ai + 0x30, ends || !robo_company() ? RF_BUG : RF_APPLEBEE);
    robo_offer(RF_APPLEBEE, RF_CROWS);
}

static void robo_things_tick(void) {
    const RoboRoom* r = &robo.room;
    for (int k = 0; k < 2 && (r->facts & RF_WHIRLS); ++k) {      /* as at 0x8007A484 */
        const uint32_t at = robo_moby(RF_WHIRL + k) + 0x48;
        if (psx_mod_read_byte(at)) continue;
        psx_mod_write_byte(at, 1);
        call_native(0x8004C214u, at, 1, 0x8006718Cu);
    }
    for (int k = 0; k < RF_ROBOTS; ++k) {
        const int i = robo_robot[k];
        if (!((r->robots >> k) & 1)) continue;
        if (robo_state(i) < 2) robo_strike(i, 0x10000u);
        /* Its dispenser stops with it (0x8007A650), also if it was only removed. */
        const int own = robo_dispenser(k);
        if (gone_byte(robo_moby(i)) && own >= 0 && robo_state(own) != 2 && !psx_mod_read_byte(robo_moby(own) + 0x49))
            psx_mod_write_byte(robo_moby(own) + 0x49, 2);
    }
}

/* An orb someone else won: our farmer has nothing more to ask, as after his own
 * thanks. The bug light also runs terrain animations 2, 10 and 11 (0x8007A574). */
static void robo_orbs_tick(void) {
    static const uint8_t farmer[3] = {RF_JOHN, RF_BARLEYCORN, RF_APPLEBEE};
    const uint8_t given = psx_mod_read_byte(W_LEVEL_FLAGS_GIVEN), next = psx_mod_read_byte(W_ROBO_ORBS) & 7 & (uint8_t)~given;
    uint8_t done = 0;
    for (int k = 0; k < 3; ++k) {
        const uint32_t ai = robo_ai(farmer[k]);
        if (!(next & (1u << k)) || robo_state(farmer[k]) || !in_ram(ai) || psx_mod_read_byte(ai + 5) == 2) continue;
        done |= (uint8_t)(1u << k);
        psx_mod_write_byte(ai + 5, 0xFF);
        if (farmer[k] != RF_JOHN) psx_mod_write_byte(ai + 2, 2);
    }
    if (!done) return;
    psx_mod_write_byte(W_LEVEL_FLAGS, psx_mod_read_byte(W_LEVEL_FLAGS) | done);
    psx_mod_write_byte(W_LEVEL_FLAGS_GIVEN, given | done);
    if (!(done & RF_LIGHT)) return;
    g_anim_remote = 1;
    call_native(W_ANIM_FN, 2, 0xFC, 0);
    call_native(W_ANIM_FN, 10, 0xFC, 0);
    call_native(W_ANIM_FN, 11, 0xFC, 0);
    g_anim_remote = 0;
}

static void robo_send(void) {
    robo.room.tag = 'V';
    robo.room.level = W_ROBOTICA;
    const int seesaw = robo_seesaw();
    robo.room.spin = seesaw < 0 ? 0 : rd(robo_ai(RF_SEESAW + seesaw));
    robo.room.angle = seesaw < 0 ? 0 : rd(robo_ai(RF_SEESAW + seesaw) + 4);
    if (spyro_mp_net_send_msg(&robo.room, sizeof robo.room)) robo.dirty = 0;
}

static void robo_idle_send(void) {
    if (!robo_active() || !robo.loaded || robo.base != g_base) return;
    robo_sample();
    if (robo.room.ride) robo.room.ride |= 0x80;
    if (robo.dirty || g_frame % 15 == 0) robo_send();
}

static void robo_reload(void) {
    if (robo.reload) return;
    robo.reload = 1;
    robo.room.leads = 0;
    if (robo.room.tag) spyro_mp_net_send_msg(&robo.room, sizeof robo.room);
}

static void robo_receive(const uint8_t* msg, int from) {
    RoboRoom in, *r = &robo.room;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    r->facts |= in.facts;
    r->blocks |= in.blocks;
    r->robots |= in.robots;
    for (int j = 0; j < RF_BUGS; ++j) if ((int8_t)(in.bug[j] - r->bug[j]) > 0) r->bug[j] = in.bug[j];
    const int known = robo.heard[from] != 0, kicked = in.kicks != robo.peer[from].kicks;
    robo.peer[from] = in;
    robo.heard[from] = g_frame ? g_frame : 1;
    const int here = robo.loaded && robo.base == g_base;
    if (here && known && kicked) robo_kick(&in);     /* before the same message says that it is used */
    r->spent |= in.spent;
    if (!here) return;
    const int k = in.ride - 1;
    if (k < 0 || k >= RF_SEESAWS || robo_seesaw_lead(k) != from || !in_ram(robo_ai(RF_SEESAW + k))) return;
    const uint32_t ai = robo_ai(RF_SEESAW + k);
    robo.fix[k] = (int32_t)((uint32_t)(in.angle - rd(ai + 4)) << 8) >> 8;
    psx_mod_write_word(ai, (uint32_t)(rd(ai) + (in.spin - rd(ai)) / 4));
}

/* We left the room: nobody else will end what our farmers were kept from seeing. */
static void robo_leave(void) {
    if (robo.loaded && !robo.reload && robo.base == psx_mod_read_word(W_MOBYS_PTR) &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_ROBOTICA && psx_mod_read_word(W_LEVEL_TICK) >= robo.tick) {
        const uint32_t ai = psx_mod_read_word(robo.base + RF_APPLEBEE * W_MOBY);
        const uint32_t block = psx_mod_read_word(robo.base + 52u * W_MOBY);
        if (in_ram(ai)) psx_mod_write_word(ai + 0x30, RF_BUG);
        if (robo.room.blocks == 0xFF && !(psx_mod_read_byte(W_LEVEL_FLAGS) & RF_PATH) && in_ram(block) &&
            in_ram(psx_mod_read_word(block))) psx_mod_write_word(psx_mod_read_word(block), RF_BLOCKS);
    }
    memset(&robo, 0, sizeof robo);
}

static void robo_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    robo.present = 1u << me->slot;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_ROBOTICA) robo.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(robo.present & (1u << slot))) robo.heard[slot] = 0;
    if (robo.reload || robo.base != g_base || tick < robo.tick) {
        const uint8_t kicks = robo.room.kicks;
        if (!robo_company()) memset(&robo.room, 0, sizeof robo.room);   /* the native checkpoint decides */
        robo.room.kicks = kicks;                     /* the others compare it with the last one they saw */
        robo.reload = robo.loaded = 0;
        robo.room.leads = 0;
        memset(robo.hit, 0, sizeof robo.hit);
        memset(robo.block_hit, 0, sizeof robo.block_hit);
        memset(robo.struck, 0, sizeof robo.struck);
        memset(robo.since, 0, sizeof robo.since);
        memset(robo.launched, 0, sizeof robo.launched);
        memset(robo.alone, 0, sizeof robo.alone);
        memset(robo.fix, 0, sizeof robo.fix);
        robo.had = 0;
        robo.base = g_base;
    }
    robo.tick = tick;
    if (tick < 5) return;
    robo_sample();
    robo_path_tick();
    robo_bugs_tick();
    robo_things_tick();
    robo_rest_tick();
    robo_seesaw_tick(peers, n);
    robo_orbs_tick();
    robo.loaded = 1;
    if (n && (robo.dirty || g_frame % (robo.room.ride ? 5 : 20) == 0)) robo_send();
}

/* Vases whose pointer is the AI block of seed dispenser 245. */
static uint32_t robo_ai_len(int i, uint32_t m, uint32_t type, uint32_t len) {
    (void)m;
    (void)type;
    return i == 243 || i == 244 ? 0 : len;
}

static int robo_awarded(void) { return psx_mod_read_byte(W_ROBO_ORBS); }

static void robo_on_leave(unsigned why) {
    (void)why;
    robo_leave();
}

static void robo_paused(uint32_t state) {
    if (state == 1 || state == 4) robo_idle_send();
}

static int robo_on_receive(const Packet* p) {
    if (!room_packet(p, W_ROBOTICA, sizeof(RoboRoom))) return 0;
    if (robo_active()) robo_receive(p->msg, p->from);
    return 1;
}

static void robo_on_tick(const Tick* t) {
    if (robo_active()) robo_tick(t->me, t->peers, t->n_peers);
}

const LevelModule robotica_level = {
    .id = W_ROBOTICA,
    .leave = robo_on_leave,
    .paused = robo_paused,
    .receive = robo_on_receive,
    .tick = robo_on_tick,
    .awarded = robo_awarded,
    .reload = robo_reload,
    .ai_len = robo_ai_len,
    .local_actor = robo_local,
    .held = robo_held,
};
