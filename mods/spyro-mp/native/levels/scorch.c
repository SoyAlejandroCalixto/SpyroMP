/* Scorch. Its scripts move the camera, zap and count for the local Spyro, so
 * each client runs its own actors. This message carries what they share: the
 * levers' results, the flagkeepers, the skill-point trees and Hunter's
 * challenge. Whoever starts a conversation with Hunter or a flagkeeper leads
 * it until it ends, at any distance. The others see a copy that only follows
 * the leader's pose. */
#include "levels.h"

enum { SC_GRETA = 4, SC_TREE = 32, SC_MONKEY = 38, SC_HUNTER = 45, SC_DOOR = 46, SC_HANDEL = 48, SC_LEVER = 49,
       SC_WHIRLWIND = 62, SC_LAST = 164 };
enum { SC_KEEPERS = 3, SC_HUNT = 3, SC_ACTORS = 4, SC_MONKEYS = 6, SC_PALMS = 7 };
enum { SC_ORB_HUNTER = 1, SC_ORB_HANDEL = 2 };
enum { SC_TERRAIN = 0x20 };       /* facts: 0..2 flags up, 3..4 doors open, 5 lever 51's terrain */
#define SC_SHOWN 0x63u            /* a state the native updates ignore */
#define W_SCORCH_ORBS    (W_LEVEL_ORBS + 15)
#define W_SCORCH_FLAGS   0x80067148u /* the same bits: objective done */
#define W_SCORCH_SAVE    0x8006718Cu /* checkpoint list; 0x8004C214(address, size, list) adds to it */
#define W_SCORCH_TALKS   0x8006ABF8u /* one byte each: one and two flags are back */
#define W_SCORCH_SKILL   0x80064714u /* bit 0: skill point earned, bit 1: show it */

typedef struct {
    int32_t pos[3];
    uint8_t turn[4], anim[8];     /* moby +0x44 and +0x3C */
} ScorchPose;

typedef struct {
    uint8_t tag, level;
    uint8_t facts, unlocked, down, returned, trees; /* bits that are only ever added */
    uint8_t rank, winner;         /* flags back when this player returned theirs: who ends the challenge */
    uint8_t done;                 /* objectives the sender finished */
    uint8_t leads;                /* bit per actor: three flagkeepers, then Hunter */
    uint8_t caught;               /* the leader's monkeys */
    uint8_t throws[SC_MONKEYS];   /* coconuts thrown at the leader's Hunter */
    uint8_t hits[SC_MONKEYS];     /* palms the sender has charged */
    uint8_t target;               /* monkey the leader's camera frames, 0 outside a round */
    uint8_t heir;                 /* slot + 1 of whoever felled the last monkey and takes the reward */
    uint8_t line;                 /* dialogue line of the leader's Hunter, for the heir */
    uint8_t count;                /* 1 + monkeys on the leader's counter, 0 while it is off */
    uint8_t phase, leg;           /* state of the leader's Hunter and the point of his route he walks to */
    uint8_t drops;                /* rounds the sender left by dying or falling, not by failing */
    ScorchPose pose[SC_ACTORS];
} ScorchRoom;

static struct {
    ScorchRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint8_t known[SPYRO_MP_MAX_PLAYERS], fresh[SPYRO_MP_MAX_PLAYERS];
    uint8_t hits[SPYRO_MP_MAX_PLAYERS][SC_MONKEYS], throws[SPYRO_MP_MAX_PLAYERS][SC_MONKEYS]; /* already replayed */
    uint32_t base, tick;          /* load the actor state below belongs to */
    unsigned present;
    uint8_t loaded, reload, dirty;
    uint8_t puppet, resting;      /* bits: follows someone else; body and mind are valid */
    uint8_t body[SC_ACTORS + SC_MONKEYS][W_MOBY], mind[SC_ACTORS + SC_MONKEYS][0x90], route[12];
    uint8_t pulled, hidden, borrowed, wide, life;
    uint8_t range[SC_MONKEYS * 2], palm[SC_MONKEYS], threw[SC_MONKEYS];
    uint8_t struck[SC_MONKEYS];   /* slot + 1 of the last player to charge each palm */
    uint8_t camera, declined;     /* we set the round's camera; the heir never answered */
    uint8_t among, counter;       /* our Spyro is among the palms; we show the leader's counter */
    uint32_t floor;               /* AI +0x58 while the reward is on offer */
    ScorchRoom round;             /* the round we follow, as last heard */
    int round_of;                 /* and whose it is */
    uint16_t arena;               /* slots alive among the palms */
    unsigned widowed;             /* since when that round has nobody */
    unsigned palm_replay[SC_MONKEYS], terrain_at, late[3], full, offered;
    uint32_t coconut[SC_PALMS];
} scorch;

static const uint8_t scorch_actor[SC_ACTORS] = {30, 19, 9, SC_HUNTER};
static const uint8_t scorch_mind[2] = {0x90, 0x5C}; /* AI bytes of a flagkeeper and of Hunter */
static const uint8_t scorch_flags[3] = {8, 18, 31};
static const uint8_t scorch_palms[SC_PALMS] = {157, 158, 159, 160, 161, 163, 164};

static uint32_t scorch_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static int scorch_active(void) {
    return g_base && g_level == W_SCORCH && g_count > SC_LAST &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_SCORCH && spyro_mp_net_my_slot() >= 0;
}

static int scorch_local(int i, uint32_t type) {
    /* Flagkeepers and their bombs, monkeys and coconuts, levers, flags,
     * skill-point palms, and the flag a keeper drops. */
    if (type == 0x1A6 || type == 0x1A8 || type == 0x17E || type == 0x1AB || type == 0x1F9 || type == 0x23C) return 1;
    return i == SC_GRETA || i == SC_HUNTER || i == SC_HANDEL || i == SC_WHIRLWIND || (i >= SC_TREE && i < SC_MONKEY) ||
           i == SC_DOOR || i == SC_DOOR + 1 || i == SC_DOOR + 6 || i == SC_DOOR + 7;
}

static uint8_t scorch_byte(int i, uint32_t off) { return psx_mod_read_byte(scorch_moby(i) + off); }

/* What this client leads. 0x56 is a keeper whose bomb has hit: it goes back
 * to its landing spot and may be asked again. */
static uint8_t scorch_leads(void) {
    uint8_t bits = 0;
    for (int k = 0; k < SC_KEEPERS; ++k) {
        const uint8_t state = scorch_byte(scorch_actor[k], 0x48);
        if (state == 0x1E || state == 7 || state == 0x56 || state == 0x5B || state == 0x5C) bits |= (uint8_t)(1u << k);
    }
    const uint8_t state = scorch_byte(SC_HUNTER, 0x48);
    if (((state && state < SC_SHOWN) || scorch.room.heir) && !(psx_mod_read_byte(W_SCORCH_FLAGS) & SC_ORB_HUNTER)) bits |= 1u << SC_HUNT;
    return bits;
}

static void scorch_send(void) {
    ScorchRoom* r = &scorch.room;
    r->tag = 'V';
    r->level = W_SCORCH;
    for (int k = 0; k < SC_ACTORS; ++k) {
        const uint32_t m = scorch_moby(scorch_actor[k]);
        if (!(r->leads & (1u << k))) continue;
        for (int c = 0; c < 3; ++c) r->pose[k].pos[c] = rd(m + 12 + 4 * (uint32_t)c);
        for (uint32_t b = 0; b < 4; ++b) r->pose[k].turn[b] = psx_mod_read_byte(m + 0x44 + b);
        for (uint32_t b = 0; b < 8; ++b) r->pose[k].anim[b] = psx_mod_read_byte(m + 0x3C + b);
    }
    if (spyro_mp_net_send_msg(r, sizeof *r)) scorch.dirty = 0;
}

/* The native scripts stand still during a dialogue or a pause, but a
 * conversation with Hunter is claimed while it is still open. */
static void scorch_idle_send(void) {
    if (!scorch_active() || !scorch.loaded || scorch.base != g_base) return;
    const uint8_t leads = scorch_leads();
    if (leads != scorch.room.leads) scorch.dirty = 1;
    scorch.room.leads = leads;
    if (scorch.dirty || g_frame % 15 == 0) scorch_send();
}

/* The level is being loaded again: nobody is led from here any more. */
static void scorch_reload(void) {
    if (scorch.reload) return;
    scorch.reload = 1;
    /* Hit by a coconut (0x5A, 0x5B, 0x61) Hunter fails for everyone. */
    if ((scorch.room.leads & (1u << SC_HUNT)) && !scorch.room.heir && scorch.room.phase >= 0x5C && scorch.room.phase <= 0x5F &&
        scorch.room.phase != 0x5D) ++scorch.room.drops;
    scorch.room.phase = 0;
    scorch.room.leads = scorch.room.heir = scorch.room.target = scorch.room.count = 0;
    if (scorch.room.tag) scorch_send();
}

static void scorch_receive(const uint8_t* msg, int from) {
    ScorchRoom in, *r = &scorch.room;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot() || in.winner >= SPYRO_MP_MAX_PLAYERS) return;
    r->facts |= in.facts;
    r->unlocked |= in.unlocked & 7;
    r->down |= in.down & 7;
    r->returned |= in.returned & 7;
    r->trees |= in.trees & 0x7F;
    if (in.rank > r->rank || (in.rank == r->rank && in.winner < r->winner)) {
        r->rank = in.rank;
        r->winner = in.winner;
    }
    scorch.peer[from] = in;
    scorch.heard[from] = g_frame;
    scorch.fresh[from] = 0xF;
}

static int scorch_here(int slot) {
    return slot != spyro_mp_net_my_slot() && (scorch.present & (1u << slot)) && scorch.heard[slot] &&
           g_frame - scorch.heard[slot] < 180;
}

static int scorch_claims(int slot, int k) {
    return slot == spyro_mp_net_my_slot() ? scorch.room.leads >> k & 1
                                          : scorch_here(slot) && (scorch.peer[slot].leads >> k & 1);
}

/* Two claims can cross: the lower slot keeps it. An heir who has taken over
 * comes before the leader who chose them. */
static int scorch_leader(int k) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!scorch_claims(slot, k)) continue;
        const int heir = (slot == spyro_mp_net_my_slot() ? scorch.room.heir : scorch.peer[slot].heir) - 1;
        return k == SC_HUNT && heir >= 0 && heir < SPYRO_MP_MAX_PLAYERS && scorch_claims(heir, k) ? heir : slot;
    }
    return -1;
}

static void scorch_keep(int k, int i, int mind) {
    const uint32_t m = scorch_moby(i), ai = psx_mod_read_word(m);
    if (!in_ram(ai) || gone_byte(m)) return;
    for (uint32_t off = 0; off < W_MOBY; ++off) scorch.body[k][off] = psx_mod_read_byte(m + off);
    for (int off = 0; off < mind; ++off) scorch.mind[k][off] = psx_mod_read_byte(ai + (uint32_t)off);
}

/* Moby bytes other than its links. */
static void scorch_put_back(int k, uint32_t m) {
    for (uint32_t off = 8; off < W_MOBY; off += 4) {
        uint32_t w;
        memcpy(&w, scorch.body[k] + off, 4);
        if (off != 0x34) psx_mod_write_word(m + off, w);
    }
}

static void scorch_place(uint32_t m, const int32_t to[3]) {
    uint32_t pos[3];
    memcpy(pos, to, sizeof pos);
    moby_place(m, pos, psx_mod_read_word(m + 0x44));
}

static void scorch_follow(int k, int leader) {
    const uint32_t m = scorch_moby(scorch_actor[k]);
    const ScorchPose* p = &scorch.peer[leader].pose[k];
    if (psx_mod_read_byte(m + 0x48) != SC_SHOWN) psx_mod_write_byte(m + 0x48, SC_SHOWN);
    psx_mod_write_word(m + 0x18, 0);
    /* With the round's camera on, Hunter's update restarts the round for a
     * Spyro below this height, even in a state it ignores (0x8007D4B4). */
    if (k == SC_HUNT) psx_mod_write_word(psx_mod_read_word(m) + 0x58, 0x80000000u);
    int32_t to[3];
    int64_t far = 0;
    for (int c = 0; c < 3; ++c) {
        const int64_t d = (int64_t)p->pos[c] - rd(m + 12 + 4 * (uint32_t)c);
        far += d * d;
    }
    for (int c = 0; c < 3; ++c) {
        const int32_t at = rd(m + 12 + 4 * (uint32_t)c);
        to[c] = far > 4096LL * 4096 ? p->pos[c] : at + (p->pos[c] - at) / 2;
    }
    if (scorch.fresh[leader] & (1u << k)) {
        scorch.fresh[leader] &= (uint8_t)~(1u << k);
        for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(m + 0x44 + b, p->turn[b]);
        for (uint32_t b = 0; b < 5; ++b) psx_mod_write_byte(m + 0x3C + b, p->anim[b]);
    }
    scorch_place(m, to);
}

/* Back to where it waits for someone to talk to it. `lost`: our own claim
 * was the later one, so what the native script changed goes back too. */
static void scorch_rest(int k, int lost) {
    const uint32_t m = scorch_moby(scorch_actor[k]), ai = psx_mod_read_word(m);
    if (!(scorch.resting & (1u << k)) || !in_ram(ai)) return;
    scorch_put_back(k, m);
    psx_mod_write_word(m + 0x18, 0);
    int32_t pos[3];
    memcpy(pos, scorch.body[k] + 12, sizeof pos);
    scorch_place(m, pos);
    if (!lost) return;
    if (k == SC_HUNT) {
        const uint32_t route = psx_mod_read_word(ai + 0x38);
        for (uint32_t off = 0; off < scorch_mind[1]; ++off) psx_mod_write_byte(ai + off, scorch.mind[k][off]);
        for (uint32_t off = 0; off < sizeof scorch.route && in_ram(route); ++off) psx_mod_write_byte(route + off, scorch.route[off]);
        psx_mod_write_word(0x80066F30u, 0);     /* counter on screen */
        /* Drop the camera that follows Hunter (0x18). 0x8001F2E4 only ends the
         * scripted one (9). */
        if (psx_mod_read_word(0x80067FECu) == 0x18) psx_mod_write_word(0x80067FECu, 0);
        call_native(0x8001F2E4u, 1, 0, 0);
    } else {
        const uint32_t busy = psx_mod_read_word(ai + 0x78);
        if (in_ram(busy) && psx_mod_read_word(busy) == m) psx_mod_write_word(busy, 0);
    }
}

static void scorch_puppet_tick(int k) {
    const uint8_t bit = (uint8_t)(1u << k);
    const int leader = scorch_leader(k), theirs = leader >= 0 && leader != spyro_mp_net_my_slot();
    if (theirs && !(scorch.puppet & bit)) {
        const int lost = scorch.room.leads & bit;
        /* A keeper first comes down here too, so its landing spot is known. */
        if (!(scorch.resting & bit) || (!lost && scorch_byte(scorch_actor[k], 0x48) != (k == SC_HUNT ? 0 : 6))) return;
        if (lost) scorch_rest(k, 1);
        scorch.room.leads &= (uint8_t)~bit;
        scorch.puppet |= bit;
    } else if (!theirs && (scorch.puppet & bit)) {
        scorch.puppet &= (uint8_t)~bit;
        scorch_rest(k, 0);
    }
    if (theirs) scorch_follow(k, leader);
}

/* Levers, their flags and doors, and what lever 51 raises. A receiver starts
 * the same actors without the camera. After a load it uses the states the
 * native checkpoint restores (bit 7 of +0x49), which skip the animation. */
static void scorch_scenery_tick(void) {
    uint8_t* facts = &scorch.room.facts;
    const uint8_t before = *facts;
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = scorch_moby(scorch_flags[k]);
        const uint8_t state = psx_mod_read_byte(m + 0x48), step = psx_mod_read_byte(m + 0x49);
        if (state == 1 || state == 2 || step) *facts |= (uint8_t)(1u << k);
        else if (*facts & (1u << k)) {
            psx_mod_write_byte(m + 0x49, scorch.loaded ? 1 : 0x81);
            psx_mod_write_byte(m + 0x4A, 0xFF);
        }
    }
    for (int k = 0; k < 4; ++k) {
        const uint32_t m = scorch_moby(SC_DOOR + (k & 1) + (k & 2 ? 6 : 0));
        const uint8_t step = psx_mod_read_byte(m + 0x49), bit = (uint8_t)(8u << (k & 1));
        if (moby_type(m) != 0x32) continue;
        if (step == 1 || step == 3 || step == 4) *facts |= bit;
        else if (*facts & bit) {
            psx_mod_write_byte(m + 0x49, 1);
            psx_mod_write_byte(m + 0x4A, 0xFF);
        }
    }
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = scorch_moby(SC_LEVER + k), ai = psx_mod_read_word(m);
        const uint8_t state = psx_mod_read_byte(m + 0x48), restored = psx_mod_read_byte(m + 0x49) & 0x80;
        if (moby_type(m) != 0x17E || !in_ram(ai)) continue;
        const int32_t door = rd(ai + 4), flag = rd(ai + 8);
        const uint8_t result = door == SC_DOOR ? 8 : door == SC_DOOR + 1 ? 16 : SC_TERRAIN;
        uint8_t raised = 0;
        for (int f = 0; f < 3; ++f) if (flag == scorch_flags[f]) raised = (uint8_t)(1u << f);
        if (state && !restored) scorch.pulled |= (uint8_t)(1u << k);
        if (result == SC_TERRAIN && (state == 5 || restored)) {
            *facts |= SC_TERRAIN;
            if (!scorch.terrain_at) scorch.terrain_at = g_frame;
        }
        /* The player who pulled it left before the door moved. */
        if ((*facts & raised) && !(*facts & result) && !state) {
            if (++scorch.late[k] > 420) *facts |= result;
        } else scorch.late[k] = 0;
        if (result == SC_TERRAIN && (*facts & SC_TERRAIN) && !scorch.terrain_at) {
            const uint8_t start[10] = {'A', 1, 0, 0, 0, 0, 0, 0, 0xFC, 0};
            run_anim(start);
            if (!scorch.loaded) call_native(W_ANIM_FRAME, 1, 0x1D, 0);
            scorch.terrain_at = g_frame - (scorch.loaded ? 0 : 180);
        }
        /* As after a checkpoint, it stays down and does nothing more. */
        if (!state && !restored && !(scorch.pulled & (1u << k)) && (*facts & raised) && (*facts & result) &&
            (result != SC_TERRAIN || g_frame - scorch.terrain_at >= 180)) psx_mod_write_byte(m + 0x49, 0x80);
    }
    if (*facts != before) scorch.dirty = 1;
}

/* Flag 31 removes Greta once. If she is gone already, the native Despawn
 * would search her list for ever (0x8004134C). */
static void scorch_greta_guard(void) {
    const uint32_t ai = psx_mod_read_word(scorch_moby(31));
    if (!in_ram(ai)) return;
    const int32_t who = rd(ai + 4);
    if (who >= 0 && who < g_count && gone_byte(scorch_moby(who))) psx_mod_write_word(ai + 4, 0xFFFFFFFFu);
}

/* Seven palms with a coconut each: a skill point and, for whoever drops the
 * last one, a life. The native counter is only right with every tree in it. */
static void scorch_palm_tick(int others) {
    ScorchRoom* r = &scorch.room;
    int n = 0;
    uint32_t counter = 0;
    for (int k = 0; k < SC_PALMS; ++k) {
        const uint32_t m = scorch_moby(scorch_palms[k]), ai = psx_mod_read_word(m), bit = 1u << k;
        if (moby_type(m) != 0x1F9 || !in_ram(ai)) return;
        const uint32_t child = psx_mod_read_word(ai), was = scorch.coconut[k];
        counter = psx_mod_read_word(ai + 4);
        if (psx_mod_read_byte(m + 0x49) == 1) {
            if (!child && !(r->trees & bit)) {
                r->trees |= (uint8_t)bit;
                scorch.dirty = 1;
                if (in_ram(was) && psx_mod_read_byte(was + 0x49) == 2) scorch.life = 1;
            } else if (in_ram(child) && (r->trees & bit)) {
                psx_mod_write_byte(child + 0x49, 1);
                psx_mod_write_word(ai, 0);
                if (!psx_mod_read_byte(m + 0x48)) { /* shake it, as at 0x8007E348 */
                    psx_mod_write_byte(m + 0x3C, psx_mod_read_byte(m + 0x3D));
                    psx_mod_write_byte(m + 0x3E, psx_mod_read_byte(m + 0x3F));
                    psx_mod_write_byte(m + 0x40, 0x72);
                    psx_mod_write_byte(m + 0x3D, 1);
                    psx_mod_write_byte(m + 0x3F, 0);
                    psx_mod_write_byte(m + 0x48, 1);
                }
            }
        }
        scorch.coconut[k] = psx_mod_read_word(ai);
        n += (r->trees >> k) & 1;
    }
    if (!others || !in_ram(counter)) return;
    psx_mod_write_word(counter, (uint32_t)n);
    if (n == SC_PALMS && !scorch.life && !(psx_mod_read_byte(W_SCORCH_SKILL) & 1)) psx_mod_write_byte(W_SCORCH_SKILL, 3);
}

static int scorch_back(void) {
    const uint8_t r = scorch.room.returned;
    return (r & 1) + (r >> 1 & 1) + (r >> 2 & 1);
}

/* Someone else brought this keeper back: leave it where the native script
 * does (state 0x5D) and send its flag up to the castle. */
static void scorch_keeper_home(int k) {
    const uint32_t m = scorch_moby(scorch_actor[k]), ai = psx_mod_read_word(m);
    const uint32_t route = psx_mod_read_word(ai + 0x84), flag = psx_mod_read_word(ai + 0x60);
    const uint32_t dropped = psx_mod_read_word(ai + 0x74);
    if (in_ram(route)) {
        const int points = (int16_t)rd16(route);
        int32_t pos[3];
        if (points > 0 && points < 64) {
            for (int c = 0; c < 3; ++c) pos[c] = rd(route + 12 + 16 * (uint32_t)(points - 1) + 4 * (uint32_t)c);
            scorch_place(m, pos);
        }
    }
    if (in_ram(flag) && moby_type(flag) == 0x1AB && !gone_byte(flag) && psx_mod_read_byte(flag + 0x48) == 3 &&
        !psx_mod_read_byte(flag + 0x49)) psx_mod_write_byte(flag + 0x49, 1);
    if (g_cpu && in_ram(dropped) && dropped >= psx_mod_read_word(W_ARRAY_END) && moby_type(dropped) == 0x23C &&
        !gone_byte(dropped)) despawn_spawned(dropped);
    psx_mod_write_word(ai + 0x60, 0);
    psx_mod_write_word(ai + 0x74, 0);
    psx_mod_write_word(m + 8, 0);
    psx_mod_write_byte(m + 0x4C, 0);
    psx_mod_write_byte(m + 0x4D, 0);
    psx_mod_write_byte(m + 0x48, 0x5D);
}

static void scorch_keeper_tick(int k) {
    ScorchRoom* r = &scorch.room;
    const uint32_t m = scorch_moby(scorch_actor[k]), ai = psx_mod_read_word(m);
    const uint8_t bit = (uint8_t)(1u << k), before = (uint8_t)(r->unlocked & bit) | (r->down & bit) | (r->returned & bit);
    if (moby_type(m) != 0x1A6 || !in_ram(ai)) return;
    const uint8_t state = psx_mod_read_byte(m + 0x48), step = psx_mod_read_byte(m + 0x49);
    /* +0x49: 1 before Handel mentions it, 2 takes the flag, 11 returned. */
    if (step >= 2 && step != 0xA) r->unlocked |= bit;
    else if (step == 1 && (r->unlocked & bit)) psx_mod_write_byte(m + 0x49, 2);
    if (step == 0xB && !(r->returned & bit)) {
        r->returned |= bit;
        r->rank = (uint8_t)scorch_back();
        r->winner = (uint8_t)spyro_mp_net_my_slot();
    }
    if (state == 2 || (r->leads & bit)) r->down |= bit;
    if (before != ((uint8_t)(r->unlocked & bit) | (r->down & bit) | (r->returned & bit))) scorch.dirty = 1;
    /* Shot down by anyone: it falls here too. */
    if (state == 0 && (r->down & bit) && !(r->returned & bit)) {
        psx_mod_write_byte(m + 0x4A, 0xFF);
        if (step >= 3 || (step && !(r->unlocked & bit)))
            psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x100000u);
    }
    if (state == 6) {
        scorch_keep(k, scorch_actor[k], scorch_mind[0]);
        scorch.resting |= bit;
    }
    if ((r->returned & bit) && step != 0xB) {
        psx_mod_write_byte(m + 0x49, 0xB);
        call_native(0x8004C214u, m + 0x49, 1, W_SCORCH_SAVE);
        /* What the count unlocks at 0x8007D020. */
        const int n = scorch_back();
        for (int j = 0; j < 2 && j < n; ++j) {
            const uint32_t next = psx_mod_read_word(scorch_moby(scorch_actor[j + 1]));
            if (psx_mod_read_byte(W_SCORCH_TALKS + (uint32_t)j) || !in_ram(next)) continue;
            psx_mod_write_byte(W_SCORCH_TALKS + (uint32_t)j, 1);
            psx_mod_write_byte(next + 2, (uint8_t)(4 + j));
        }
    }
    if ((r->returned & bit) && state != 0x5D && !(r->leads & bit) && scorch_leader(k) < 0) {
        scorch.puppet &= (uint8_t)~bit;
        scorch_keeper_home(k);
        return;
    }
    scorch_puppet_tick(k);
}

/* Handel counts the keepers when he speaks. Two players can arrive at once
 * and each see two of them. Then the one chosen by rank speaks to him again. */
static void scorch_handel_tick(void) {
    const uint32_t m = scorch_moby(SC_HANDEL), ai = psx_mod_read_word(m);
    const uint8_t orbs = psx_mod_read_byte(W_SCORCH_ORBS), flags = psx_mod_read_byte(W_SCORCH_FLAGS);
    if (!in_ram(ai)) return;
    if (orbs & ~flags & SC_ORB_HANDEL) psx_mod_write_byte(W_SCORCH_FLAGS, flags | SC_ORB_HANDEL);
    if (scorch_back() < SC_KEEPERS || ((orbs | flags) & SC_ORB_HANDEL) || psx_mod_read_byte(m + 0x48) || (scorch.room.leads & 7)) {
        scorch.full = 0;
        return;
    }
    if (!scorch.full) scorch.full = g_frame;
    if (scorch.room.winner == spyro_mp_net_my_slot()) {
        if (scorch.present != 1u << spyro_mp_net_my_slot() && g_frame - scorch.full == 30 && !psx_mod_read_byte(ai + 5))
            psx_mod_write_byte(ai + 5, 2);
    } else if (scorch.present & (1u << scorch.room.winner)) psx_mod_write_byte(ai + 5, 0);
}

static void scorch_hide_monkey(int j) {
    const uint32_t m = scorch_moby(SC_MONKEY + j);
    if (gone_byte(m)) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
}

static void scorch_show_monkey(int j) {
    const uint32_t m = scorch_moby(SC_MONKEY + j), ai = psx_mod_read_word(m);
    const uint8_t* body = scorch.body[SC_ACTORS + j];
    if (!gone_byte(m) || body[0x48] >= 0xFDu || (body[0x36] | body[0x37] << 8) != 0x1A8 || !in_ram(ai)) return;
    scorch_put_back(SC_ACTORS + j, m);
    psx_mod_write_word(m + 0x18, 0);
    const uint32_t cell = ((uint32_t)rd(m + 12) >> 13) + (((uint32_t)rd(m + 16) >> 13) << 5);
    const uint32_t head = psx_mod_read_word(W_BUCKETS) + 4 * cell;
    psx_mod_write_word(m + 0x34, (psx_mod_read_word(m + 0x34) & 0xFFFF0000u) | cell);
    psx_mod_write_word(m + 4, psx_mod_read_word(head));
    psx_mod_write_word(head, m);
}

/* The player who led the round died, fell or left. Whoever is still among the
 * palms goes on from the same tree with the monkeys already caught. */
static void scorch_adopt(uint32_t hunter, uint32_t ai) {
    ScorchRoom* r = &scorch.room;
    const ScorchRoom* p = &scorch.round;
    const uint8_t bit = 1u << SC_HUNT;
    const uint32_t route = psx_mod_read_word(ai + 0x38);
    int caught = 0;
    scorch_rest(SC_HUNT, 1);
    scorch.puppet &= (uint8_t)~bit;
    if (!(scorch.resting & bit) || !in_ram(route)) return;
    for (int j = 0; j < SC_MONKEYS; ++j) {
        if (!(p->caught & (1u << j))) continue;
        ++caught;
        scorch_hide_monkey(j);
        mark_collected(SC_MONKEY + j);
        scorch.hidden &= (uint8_t)~(1u << j);
    }
    /* The last one was already in his hands: he still has to count it. */
    const int last = caught >= SC_MONKEYS;
    wr16(ai + 0x54, (uint16_t)(last ? SC_MONKEYS - 1 : caught));
    wr16(ai + 0x56, 0xB4);
    wr16(route + 2, p->leg);
    psx_mod_write_byte(ai + 2, p->line);
    for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(hunter + 0x44 + b, p->pose[SC_HUNT].turn[b]);
    scorch_place(hunter, p->pose[SC_HUNT].pos);
    const uint8_t state = last ? 0x5F : p->phase == 0x5E ? 0x5E : 0x5C, anim = state == 0x5C ? 2 : state == 0x5E ? 3 : 5;
    psx_mod_write_byte(hunter + 0x4A, 0xFF);
    psx_mod_write_byte(hunter + 0x49, 0);
    psx_mod_write_byte(hunter + 0x40, 0x72); /* change of animation, as at 0x8007D7A0 */
    psx_mod_write_byte(hunter + 0x3D, anim);
    psx_mod_write_byte(hunter + 0x3F, 0);
    psx_mod_write_byte(hunter + 0x48, state);
    psx_mod_write_word(0x80066FECu, (uint32_t)(last ? SC_MONKEYS - 1 : caught));
    psx_mod_write_word(0x80066F30u, 1);
    const int32_t next = rd(ai + 0x3C + 4 * (uint32_t)(last ? SC_MONKEYS - 1 : caught));
    if (next >= SC_MONKEY && next < SC_MONKEY + SC_MONKEYS) {
        psx_mod_write_word(0x80067FF0u, scorch_moby(next));
        psx_mod_write_word(0x80067FECu, 0x18);
    }
    scorch.camera = scorch.counter = scorch.among = 0;
    r->leads |= bit;
    scorch.dirty = 1;
}

/* Returns 1 while the round we follow has nobody but may still go on. */
static int scorch_orphan(uint32_t hunter, uint32_t ai) {
    const int me = spyro_mp_net_my_slot(), old = scorch.round_of;
    const uint8_t phase = scorch.round.phase;
    if (!(scorch.puppet & (1u << SC_HUNT)) || scorch_leader(SC_HUNT) >= 0 || (psx_mod_read_byte(W_SCORCH_FLAGS) & SC_ORB_HUNTER) ||
        (scorch_here(old) && scorch.peer[old].drops == scorch.round.drops) || phase < 0x5C || phase > 0x5F || phase == 0x5D) {
        scorch.widowed = 0;
        return 0;
    }
    if (!scorch.widowed) scorch.widowed = g_frame;
    const uint16_t others = scorch.arena & (uint16_t)~(1u << me) & (uint16_t)~(1u << old);
    const unsigned age = g_frame - scorch.widowed;
    if (scorch.arena & (1u << me)) {
        if ((others & ((1u << me) - 1)) && age <= 60) return 1;
        scorch.widowed = 0;
        scorch_adopt(hunter, ai);
        return 0;
    }
    return others && age < 120;
}

/* The sixth monkey is in Hunter's hands (state 0x5F, five counted). Whoever
 * felled it plays the rest: their Hunter counts it, zaps them and gives the
 * orb. The leader waits for them, and goes on alone if they never answer. */
static void scorch_heir_tick(uint32_t hunter, uint32_t ai) {
    ScorchRoom* r = &scorch.room;
    const int me = spyro_mp_net_my_slot();
    const uint8_t bit = 1u << SC_HUNT;
    if (r->heir) {
        const int heir = r->heir - 1;
        const int taken = scorch_here(heir) && ((scorch.peer[heir].leads & bit) || (scorch.peer[heir].done & SC_ORB_HUNTER));
        if (taken) {
            r->heir = 0;
            r->leads &= (uint8_t)~bit;
            scorch_rest(SC_HUNT, 1);
            scorch.dirty = 1;
        } else if (!scorch_here(heir) || g_frame - scorch.offered > 300) {
            r->heir = 0;
            scorch.declined = 1;
            psx_mod_write_word(ai + 0x58, scorch.floor);
            psx_mod_write_byte(hunter + 0x48, 0x5F);
            scorch.dirty = 1;
        }
        return;
    }
    if (r->leads & bit) {
        const int last = rd(ai + 0x3C + 4 * (SC_MONKEYS - 1)) - SC_MONKEY;
        if (psx_mod_read_byte(hunter + 0x48) != 0x5F || rd16(ai + 0x54) != SC_MONKEYS - 1 || scorch.declined ||
            last < 0 || last >= SC_MONKEYS || !scorch.struck[last]) return;
        const int heir = scorch.struck[last] - 1;
        if (heir == me || !scorch_here(heir)) return;
        r->heir = (uint8_t)(heir + 1);
        scorch.offered = g_frame;
        scorch.floor = psx_mod_read_word(ai + 0x58);
        psx_mod_write_word(ai + 0x58, 0x80000000u);
        psx_mod_write_byte(hunter + 0x48, SC_SHOWN);
        scorch.dirty = 1;
        return;
    }
    if (!(scorch.puppet & bit) || (psx_mod_read_byte(W_SCORCH_FLAGS) & SC_ORB_HUNTER)) return;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!scorch_claims(slot, SC_HUNT) || scorch.peer[slot].heir != me + 1) continue;
        scorch.puppet &= (uint8_t)~bit;
        scorch.hidden = 0;
        for (int j = 0; j < SC_MONKEYS; ++j) {
            scorch_hide_monkey(j);
            mark_collected(SC_MONKEY + j);
        }
        wr16(ai + 0x54, SC_MONKEYS - 1);
        psx_mod_write_byte(ai + 2, scorch.peer[slot].line);
        psx_mod_write_byte(hunter + 0x48, 0x5F);
        r->leads |= bit;
        scorch.dirty = 1;
        return;
    }
}

static int scorch_near_palms(const int32_t at[3], int64_t reach, int32_t below) {
    if (!(scorch.resting & (1u << SC_HUNT))) return 0;
    int32_t ground;
    memcpy(&ground, scorch.body[SC_HUNT] + 20, 4);
    if (at[2] < ground - below) return 0;
    for (int j = 0; j < SC_MONKEYS; ++j) {
        const uint32_t palm = scorch_moby(SC_TREE + j);
        const int64_t dx = (int64_t)at[0] - rd(palm + 12), dy = (int64_t)at[1] - rd(palm + 16);
        if (dx * dx + dy * dy < reach * reach) return 1;
    }
    return 0;
}

static int scorch_among_palms(void) {
    const int32_t at[3] = {rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8)};
    return scorch_near_palms(at, scorch.among ? 10000 : 9000, scorch.among ? 1536 : 1024);
}

/* Everyone among the palms gets the round's camera (mode 0x18), aimed at the
 * same monkey as the leader's, and the leader's counter. */
static void scorch_join_round(int target, int count) {
    scorch.among = (target || count) && scorch_among_palms();
    const uint32_t wanted = psx_mod_read_word(0x80067FECu);
    if (scorch.among && target >= SC_MONKEY && target < SC_MONKEY + SC_MONKEYS) {
        const uint32_t m = scorch_moby(target);
        if ((!wanted && !psx_mod_read_word(0x80067ED0u)) ||
            (wanted == 0x18 && scorch.camera && psx_mod_read_word(0x80067FF0u) != m)) {
            psx_mod_write_word(0x80067FF0u, m);
            psx_mod_write_word(0x80067FECu, 0x18);
            scorch.camera = 1;
        }
    } else if (scorch.camera) {
        if (wanted == 0x18) psx_mod_write_word(0x80067FECu, 0);
        scorch.camera = 0;
    }
    /* Mode 1 may replace the tree counter (mode 2), as in a native round. The
     * trees put theirs back once the mode is 0. */
    if (scorch.among && count > 0 && count <= SC_MONKEYS + 1) {
        psx_mod_write_word(0x80066FECu, (uint32_t)count - 1);
        psx_mod_write_word(0x80066F30u, 1);
        scorch.counter = 1;
    } else if (scorch.counter) {
        if (psx_mod_read_word(0x80066F30u) == 1) psx_mod_write_word(0x80066F30u, 0);
        scorch.counter = 0;
    }
}

/* Palms and monkeys run here as well. A palm charged by anyone shakes for
 * everyone, so any player can feed the leader's Hunter. */
static void scorch_hunt_tick(void) {
    ScorchRoom* r = &scorch.room;
    const uint32_t hunter = scorch_moby(SC_HUNTER), ai = psx_mod_read_word(hunter);
    if (moby_type(hunter) != 0x1B9 || !in_ram(ai)) return;
    const int me = spyro_mp_net_my_slot();
    const uint8_t orbs = psx_mod_read_byte(W_SCORCH_ORBS), flags = psx_mod_read_byte(W_SCORCH_FLAGS);
    int finisher = -1;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (scorch_here(slot) && (scorch.peer[slot].done & SC_ORB_HUNTER)) finisher = slot;
    if (!(flags & SC_ORB_HUNTER) && ((orbs & SC_ORB_HUNTER) || finisher >= 0) && !(r->leads & (1u << SC_HUNT))) {
        psx_mod_write_byte(W_SCORCH_FLAGS, flags | SC_ORB_HUNTER);
        scorch.borrowed |= SC_ORB_HUNTER;
    }
    if (!psx_mod_read_byte(hunter + 0x48) && !(scorch.puppet & (1u << SC_HUNT))) {
        const uint32_t route = psx_mod_read_word(ai + 0x38);
        scorch_keep(SC_HUNT, SC_HUNTER, scorch_mind[1]);
        for (uint32_t off = 0; off < sizeof scorch.route && in_ram(route); ++off) scorch.route[off] = psx_mod_read_byte(route + off);
        scorch.resting |= 1u << SC_HUNT;
    }
    /* We fell off: Hunter starts the round again (0x8007D54C). With another
     * player among the palms it goes on with them instead. */
    if ((r->leads & (1u << SC_HUNT)) && psx_mod_read_byte(hunter + 0x48) == 0x62 && !r->heir && (scorch.arena & ~(1u << me))) {
        for (int j = 0; j < SC_MONKEYS; ++j) if (gone_byte(scorch_moby(SC_MONKEY + j))) scorch.hidden |= (uint8_t)(1u << j);
        ++r->drops;
        r->phase = 0;
        r->leads &= (uint8_t)~(1u << SC_HUNT);
        scorch_rest(SC_HUNT, 1);
        scorch.dirty = 1;
    }
    scorch_heir_tick(hunter, ai);
    if (scorch_orphan(hunter, ai)) return;
    const int leader = scorch_leader(SC_HUNT);
    scorch_puppet_tick(SC_HUNT);

    const int over = psx_mod_read_byte(W_SCORCH_FLAGS) & SC_ORB_HUNTER, theirs = leader >= 0 && leader != me;
    const uint8_t caught = theirs ? scorch.peer[leader].caught : 0;
    r->caught = 0;
    for (int j = 0; j < SC_MONKEYS; ++j) {
        const uint32_t m = scorch_moby(SC_MONKEY + j), palm = scorch_moby(SC_TREE + j);
        if (over && scorch.borrowed) {
            scorch_hide_monkey(j);
            mark_collected(SC_MONKEY + j);
        } else if (caught & (1u << j)) {
            scorch_hide_monkey(j);
            scorch.hidden |= (uint8_t)(1u << j);
        } else if (scorch.hidden & (1u << j)) {
            scorch.hidden &= (uint8_t)~(1u << j);
            scorch_show_monkey(j);
        }
        if (leader == me && gone_byte(m)) r->caught |= (uint8_t)(1u << j);

        const uint8_t shaking = psx_mod_read_byte(palm + 0x48), aim = !gone_byte(m) && psx_mod_read_byte(m + 0x49) == 2;
        if (scorch.loaded && shaking && !scorch.palm[j] && g_frame - scorch.palm_replay[j] > 60) {
            ++r->hits[j];
            scorch.struck[j] = (uint8_t)(me + 1);
            scorch.dirty = 1;
        }
        scorch.palm[j] = shaking;
        if (leader == me && aim && !scorch.threw[j]) {
            ++r->throws[j];
            scorch.dirty = 1;
        }
        scorch.threw[j] = aim;
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
            if (!scorch_here(slot)) continue;
            const ScorchRoom* p = &scorch.peer[slot];
            const int hit = scorch.known[slot] && scorch.hits[slot][j] != p->hits[j];
            const int threw = scorch.known[slot] && scorch.throws[slot][j] != p->throws[j];
            scorch.hits[slot][j] = p->hits[j];
            scorch.throws[slot][j] = p->throws[j];
            /* 0x10000000 keeps the palm from pushing our Spyro back. */
            if (hit && !shaking) {
                psx_mod_write_word(palm + 0x18, psx_mod_read_word(palm + 0x18) | 0x10020000u);
                scorch.palm_replay[j] = g_frame;
                scorch.struck[j] = (uint8_t)(slot + 1);
            }
            if (threw && slot == leader && !gone_byte(m) && !psx_mod_read_byte(m + 0x48)) psx_mod_write_byte(m + 0x49, 2);
        }
    }
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) scorch.known[slot] = scorch_here(slot) != 0;
    const uint8_t state = psx_mod_read_byte(hunter + 0x48);
    const int round = (int16_t)rd16(ai + 0x54);
    r->target = leader == me && state > 1 && state != 0x5D && round >= 0 && round < SC_MONKEYS
                    ? (uint8_t)rd(ai + 0x3C + 4 * (uint32_t)round) : 0;
    r->line = psx_mod_read_byte(ai + 2);
    if (theirs) {
        scorch.round = scorch.peer[leader];
        scorch.round_of = leader;
    }
    r->phase = leader == me ? state : 0;
    r->leg = (uint8_t)rd16(psx_mod_read_word(ai + 0x38) + 2);
    r->count = leader == me && psx_mod_read_word(0x80066F30u) == 1 ? (uint8_t)(psx_mod_read_word(0x80066FECu) + 1) : 0;
    /* Our own round moves the camera and the counter by itself. */
    if (leader == me) scorch.camera = scorch.counter = scorch.among = 0;
    else scorch_join_round(theirs ? scorch.peer[leader].target : 0, theirs ? scorch.peer[leader].count : 0);
    /* A partner's palm can be far from us and still has to shake. */
    if ((leader >= 0) != scorch.wide) {
        scorch.wide = leader >= 0;
        for (int j = 0; j < 2 * SC_MONKEYS; ++j) {
            const uint32_t m = scorch_moby(SC_TREE + j);
            if (scorch.wide) scorch.range[j] = psx_mod_read_byte(m + 0x4A);
            psx_mod_write_byte(m + 0x4A, scorch.wide ? 0xFF : scorch.range[j]);
        }
    }
    r->done = (uint8_t)(psx_mod_read_byte(W_SCORCH_FLAGS) & ~scorch.borrowed);
}

/* The orb belongs to whoever finished, while they are still here. */
static int scorch_talk_blocked(uint32_t npc) {
    const uint8_t orbs = psx_mod_read_byte(W_SCORCH_ORBS);
    if (npc == scorch_moby(SC_HUNTER) && scorch.borrowed && !(orbs & SC_ORB_HUNTER)) {
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
            if (scorch_here(slot) && (scorch.peer[slot].done & SC_ORB_HUNTER)) return 1;
    }
    return npc == scorch_moby(SC_HANDEL) && scorch_back() == SC_KEEPERS && !(orbs & SC_ORB_HANDEL) &&
           scorch.room.winner != spyro_mp_net_my_slot() && scorch_here(scorch.room.winner);
}

static void scorch_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    const unsigned mine = 1u << me->slot;
    scorch.present = mine;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_SCORCH) scorch.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(scorch.present & (1u << slot))) scorch.known[slot] = 0, scorch.heard[slot] = 0;
    uint16_t arena = 0;
    for (int i = -1; i < n; ++i) {
        int32_t at[3];
        if (i < 0 ? psx_mod_read_word(W_STATE_ADDR) == 3 : peers[i].cur.level != W_SCORCH || peers[i].cur.game_state == 3) continue;
        for (uint32_t c = 0; c < 3; ++c) {
            at[c] = rd(W_SPYRO_ADDR + 4 * c);
            if (i >= 0) memcpy(&at[c], peers[i].cur.block + 4 * c, 4);
        }
        if (scorch_near_palms(at, 10000, 1024)) arena |= (uint16_t)(1u << (i < 0 ? me->slot : peers[i].slot));
    }
    scorch.arena = arena;
    if (scorch.reload || scorch.base != g_base || tick < scorch.tick) {
        /* A new load of the actors. What the room did stays while someone
         * else is here. Alone, the native checkpoint decides. */
        scorch.reload = scorch.loaded = scorch.puppet = scorch.resting = 0;
        scorch.pulled = scorch.hidden = scorch.borrowed = scorch.wide = scorch.life = 0;
        scorch.camera = scorch.counter = scorch.among = scorch.declined = scorch.room.heir = scorch.room.phase = 0;
        scorch.widowed = 0;
        memset(scorch.struck, 0, sizeof scorch.struck);
        scorch.terrain_at = scorch.full = 0;
        memset(scorch.late, 0, sizeof scorch.late);
        memset(scorch.coconut, 0, sizeof scorch.coconut);
        memset(scorch.palm, 0, sizeof scorch.palm);
        memset(scorch.threw, 0, sizeof scorch.threw);
        scorch.base = g_base;
        scorch.room.leads = 0;
        if (scorch.present == mine) memset(&scorch.room, 0, sizeof scorch.room);
    }
    scorch.tick = tick;
    scorch_greta_guard();
    if (tick < 5) return;
    if (!scorch.loaded)
        for (int j = 0; j < SC_MONKEYS; ++j) {
            memset(scorch.body[SC_ACTORS + j], 0xFF, W_MOBY);
            scorch_keep(SC_ACTORS + j, SC_MONKEY + j, 0);
        }
    const uint8_t leads = scorch_leads();
    if (leads != scorch.room.leads) scorch.dirty = 1;
    scorch.room.leads = leads;
    scorch_scenery_tick();
    scorch_palm_tick(scorch.present != mine);
    for (int k = 0; k < SC_KEEPERS; ++k) scorch_keeper_tick(k);
    scorch_handel_tick();
    scorch_hunt_tick();
    scorch.loaded = 1;
    if (n && (scorch.dirty || g_frame % (scorch.room.leads ? 2 : 20) == 0)) scorch_send();
}

static int scorch_local_anim(uint32_t id) { return id == 1; }   /* Lever 51 */

static int scorch_talk_check(CPUState* cpu) {
    if (!scorch_active() || !scorch_talk_blocked(cpu->a0)) return 0;
    cpu->v0 = 0;
    return 1;
}

static int scorch_awarded(void) { return psx_mod_read_byte(W_SCORCH_ORBS); }

static void scorch_reset(void) { memset(&scorch, 0, sizeof scorch); }

static void scorch_leave(unsigned why) {
    (void)why;
    scorch_reset();
}

static void scorch_paused(uint32_t state) {
    if (state == 1 || state == 4) scorch_idle_send();
}

static int scorch_on_receive(const Packet* p) {
    if (!room_packet(p, W_SCORCH, sizeof(ScorchRoom))) return 0;
    if (scorch_active()) scorch_receive(p->msg, p->from);
    return 1;
}

static void scorch_on_tick(const Tick* t) {
    if (scorch_active()) scorch_tick(t->me, t->peers, t->n_peers);
}

const LevelModule scorch_level = {
    .id = W_SCORCH,
    .reset = scorch_reset,
    .leave = scorch_leave,
    .paused = scorch_paused,
    .receive = scorch_on_receive,
    .tick = scorch_on_tick,
    .awarded = scorch_awarded,
    .reload = scorch_reload,
    .local_actor = scorch_local,
    .local_anim = scorch_local_anim,
    .on_talk_check = scorch_talk_check,
};
