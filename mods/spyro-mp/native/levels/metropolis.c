/* Metropolis. The droids zap, film and talk to the local Spyro, and the lifts
 * drive him, so they run locally. So do the ox, its bomb dispenser and its bombs,
 * which are linked by pointers. This message carries what the droids look at: the
 * saucers shot down and the hits on the ox. The scene of each orb is for whoever
 * ends it. The player who leads the ox decides when it throws, so everyone gets the
 * same bombs, and a bomb that a player blows back flies for everyone. A lift
 * moves for everyone but only drives whoever rides it, and the droids remember what
 * they said to anyone. The shots are in actors/shots.c. */
#include "levels.h"

enum { MT_INVENTOR = 29, MT_LOGISTICS = 24, MT_OX = 28, MT_DISPENSER = 41, MT_SAUCERS = 8, MT_LIFTS = 4, MT_DROIDS = 4, MT_FIRST = 0x07 };
enum { MT_TALK = 1, MT_WAVE1 = 2, MT_WAVE2 = 4, MT_HERD = 8,   /* as in the level's flags; also in `leads` */
       MT_SECOND = 16 };                                       /* facts: the second wave is out */
#define W_METRO_ORBS   (W_LEVEL_ORBS + 26)
#define W_METRO_SCORE  0x80066FECu    /* saucers down in this wave */
#define W_METRO_GOAL   0x80067084u    /* 3, then 5 */
#define W_METRO_WAVE   0x80066F30u    /* 1 while a wave counts, 2 on the ice */
#define MT_SAUCER 0x252u

#define MT_BOMB   0x27Fu
#define MT_TRAIL  0x407u              /* keeps the trails of the shots; its AI is a ring of buffers */
#define MT_WAIT   0x200u              /* timer of an ox that waits for its leader's */

typedef struct {
    uint8_t tag, level;
    uint8_t facts, leads;
    uint8_t down, hits;               /* saucers; hits on the ox */
    uint8_t near, throws, beat;       /* at the ox: 1 leads its throws, 2 follows; bombs it has thrown at our client; which way the next goes */
    uint8_t kicks, bursts;            /* bombs we have blown back; those that blew up here */
    uint8_t floors, trip[MT_LIFTS];   /* where each lift is or goes, and how many times we moved it */
    uint8_t talks[MT_DROIDS], line[MT_DROIDS], mood[MT_DROIDS];   /* conversations here, and where each left its droid (AI +2, +4) */
    int32_t kick[6];                  /* the last one: where it was, and its speed */
    int32_t burst[3];                 /* where the last one blew up */
    uint8_t kick_id, burst_id;        /* which they were: the number of the throw */
    uint8_t roll_id[2], rolls;        /* bombs rolling at the leader's, for whoever has just come */
    int32_t roll[2][8];               /* where, speed, life left (AI +4), on the ground (+0x49) */
} MetroRoom;
_Static_assert(sizeof(MetroRoom) <= SPYRO_MP_MSG_MAX, "Metropolis summary must fit a world message");

static struct {
    MetroRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint32_t base, tick;
    unsigned present;
    uint8_t loaded, reload, dirty;
    unsigned hit[MT_SAUCERS];         /* since when we replay someone's hit */
    unsigned struck[3], since[3], claimed[3];   /* waves and ox: our last hit; since when nobody, or we, claim the end */
    unsigned ours, theirs;            /* last bomb blown back by us, and by someone else */
    unsigned threw[SPYRO_MP_MAX_PLAYERS], call; /* last throw of each player's ox; the one ours has to answer */
    struct { uint32_t moby; uint8_t id, step; unsigned born; } bomb[8];            /* flying ones. step 1: blown back, 2: blew up */
    uint8_t id;                       /* throw that our ox is making: who leads it and its number */
    uint8_t seen[8], seen_n;          /* the last bombs that have been here */
    unsigned thrown;
    uint8_t claims;                   /* our Inventor has to award the wave, wherever we are */
    uint8_t ox, lift[MT_LIFTS], droid[MT_DROIDS];   /* their states on the last tick */
    unsigned moved[MT_LIFTS];         /* when someone else's trip last moved ours */
    uint8_t want[MT_LIFTS];           /* floor + 1 where theirs went, until ours is there */
} metro;

static const uint8_t metro_saucers[MT_SAUCERS] = {36, 44, 45, 19, 25, 31, 34, 35};   /* the first wave is MT_FIRST */
static const uint8_t metro_droids[MT_DROIDS] = {22, 24, 29, 32};

static uint32_t metro_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static uint32_t metro_ai(int i) { return psx_mod_read_word(metro_moby(i)); }

static uint8_t metro_state(int i) { return psx_mod_read_byte(metro_moby(i) + 0x48); }

static int metro_active(void) {
    return g_base && g_level == W_METROPOLIS && g_count == 198 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_METROPOLIS && spyro_mp_net_my_slot() >= 0;
}

static int metro_local(int i, uint32_t type) {
    (void)i;
    /* Droids, ox, dispenser, bombs, ice, lifts and their helper, trails. */
    return type == 0x250 || type == 0x251 || type == 0x253 || type == 0x28E || type == MT_BOMB || type == 0x41A ||
           type == 0x286 || type == 0x287 || type == 0x416 || type == MT_TRAIL;
}

/* AI bytes that travel. After these a saucer has the pointer to the ball it holds,
 * its trail and its sound, and a 0x291 the trail of its shot. A streamed pointer
 * names some other moby here, and shooting it brings a freed slot back to life. */
static int metro_ai_len(uint32_t type, int len) {
    const int own = type == MT_SAUCER ? 0x3C : type == 0x291 ? 0x28 : len;
    return len < own ? len : own;
}

static int metro_saucer(int i) {
    for (int j = 0; j < MT_SAUCERS; ++j) if (metro_saucers[j] == i) return j;
    return -1;
}

/* Only `down` says which saucers fell: a plain despawn would not count. */
static int metro_counts(int i) { return metro_active() && metro_saucer(i) >= 0; }

static int metro_held(int i) {
    const int j = metro_active() ? metro_saucer(i) : -1;
    if (j < 0) return 0;
    return gone_byte(metro_moby(i)) || (metro.base == g_base && (metro.room.down >> j & 1)) ||
           (psx_mod_read_word(metro_moby(i) + 0x18) & 0x30000u);
}

/* The Inventor forgets the wave of a Spyro outside the arena (0x8007CB98), who may
 * have shot the last saucer from there. */
static void metro_distance(CPUState* cpu) {
    const uint32_t ra = cpu->ra;
    g_mp_api->base(cpu);
    if (ra == 0x8007CBA0u && metro.claims && metro_active()) cpu->v0 = 0;
}

static int metro_here(int slot) {
    return slot != spyro_mp_net_my_slot() && (metro.present & (1u << slot)) && metro.heard[slot] &&
           g_frame - metro.heard[slot] < 360;
}

static int metro_company(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (metro_here(slot)) return 1;
    return 0;
}

static int metro_other(uint8_t bit) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (metro_here(slot) && (metro.peer[slot].leads & bit)) return slot;
    return -1;
}

static unsigned metro_now(void) { return g_frame ? g_frame : 1; }

static void metro_strike(int i, uint32_t damage) {
    const uint32_t m = metro_moby(i);
    if (!psx_mod_read_byte(m + 0x51)) psx_mod_write_byte(m + 0x51, 0x80);    /* 0: away from our Spyro */
    psx_mod_write_byte(m + 0x4A, 0xFF);                                       /* at any distance */
    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | damage);
}

static int metro_bits(unsigned v) {
    int n = 0;
    for (; v; v &= v - 1) ++n;
    return n;
}

/* Where the Inventor counts a wave (0x8007CB70). */
static int metro_arena(void) {
    const int64_t dx = rd(W_SPYRO_ADDR) - 0x1A800, dy = rd(W_SPYRO_ADDR + 4) - 0x18800;
    return dx * dx + dy * dy < (int64_t)0x6018 * 0x6018 && rd(W_SPYRO_ADDR + 8) >= 0x7918;
}

/* As the balls of the two shooters need them before they fly. */
static uint32_t metro_trail(void) {
    const uint32_t m = metro_moby(30), ai = psx_mod_read_word(m);
    return moby_type(m) == MT_TRAIL && in_ram(ai) ? ai : 0;
}

void metro_shot_ready(uint32_t m, uint32_t shooter) {
    const uint32_t ai = psx_mod_read_word(m), ring = metro_trail(), mind = psx_mod_read_word(shooter);
    if (!ring) return;
    if (moby_type(m) == MT_BALL) {                   /* the next buffer (0x8007E2D0) */
        uint32_t at = psx_mod_read_word(ring) + 0x168u;
        if (at >= 5u * 0x168u) at = 0;
        psx_mod_write_word(ring, at);
        psx_mod_write_word(ai + 8, ring + at + 0x0Cu);
        psx_mod_write_word(ring + at + 0x0Cu, 0);
        psx_mod_write_word(ai + 0x0C, 0);            /* no trail drawn yet */
    } else if (in_ram(mind)) {                       /* 0x800806E0 */
        psx_mod_write_word(ai, mind + 0x28u);
        psx_mod_write_word(mind + 0x28u, 0);
        psx_mod_write_word(ai + 4, 0);
        psx_mod_write_word(ai + 8, psx_mod_read_word(ring + 4));
        psx_mod_write_word(ai + 0x0C, psx_mod_read_word(ring + 8));
        psx_mod_write_byte(m + 0x49, 0);             /* its trail starts here */
    }
}

/* A ball that will not be thrown fades out with its rings. */
void metro_ball_drop(uint32_t m) {
    if (in_ram(m) && moby_type(m) == MT_BALL && psx_mod_read_byte(m + 0x48) < 0x80) psx_mod_write_byte(m + 0x48, 0x3D);
}

static void metro_sample(void) {
    MetroRoom* r = &metro.room;
    const MetroRoom before = *r;
    const uint8_t flags = psx_mod_read_byte(W_LEVEL_FLAGS);
    r->facts |= flags & (MT_WAVE1 | MT_WAVE2 | MT_HERD);
    if (psx_mod_read_word(W_METRO_WAVE) == 1 && psx_mod_read_word(W_METRO_GOAL) == 5 && (flags & MT_WAVE1)) r->facts |= MT_SECOND;
    for (int j = 0; j < MT_SAUCERS; ++j) {
        const uint8_t bit = (uint8_t)(1u << j);
        const int k = !(bit & MT_FIRST);
        if ((r->down & bit) || !gone_byte(metro_moby(metro_saucers[j]))) continue;
        r->down |= bit;
        if (!metro.loaded) continue;                 /* down before this load */
        metro.struck[k] = metro_now();
        const uint8_t wave = k ? 0xFFu & ~MT_FIRST : MT_FIRST;
        if ((r->down & wave) == wave) r->leads |= k ? MT_WAVE2 : MT_WAVE1;
    }
    const uint32_t ox = metro_ai(MT_OX);
    const uint8_t state = metro_state(MT_OX);
    int hits = r->hits;
    if (state == 4 || state >= 0x80) hits = 5;
    else if (in_ram(ox)) hits = 5 - rd(ox + 8);
    if (hits > r->hits && hits <= 5) {
        /* A copy of someone else's bomb hits it here too, and that is their hit. */
        const int copy = metro.theirs && g_frame - metro.theirs < 300 && (!metro.ours || metro.ours < metro.theirs);
        r->hits = (uint8_t)hits;
        if (metro.loaded && !copy) {
            metro.struck[2] = metro_now();
            if (hits == 5) r->leads |= MT_HERD;
        }
    }
    r->leads &= (uint8_t)~r->facts;
    for (int k = 0; k < MT_LIFTS; ++k) {
        const uint8_t now = metro_state(37 + k), bit = (uint8_t)(1u << k);
        const uint32_t ai = metro_ai(37 + k);
        if (!in_ram(ai)) continue;
        const int up = psx_mod_read_byte(ai + 0x17) != 0, goes = now == 1 || now == 2 ? !up : up;
        r->floors = (uint8_t)(goes ? r->floors | bit : r->floors & ~bit);
        if (metro.loaded && (now == 1 || now == 2) && metro.lift[k] != 1 && metro.lift[k] != 2 &&
            !(metro.moved[k] && g_frame - metro.moved[k] < 10)) {
            ++r->trip[k];
            metro.want[k] = 0;
        }
        metro.lift[k] = now;
    }
    for (int k = 0; k < MT_DROIDS; ++k) {
        const uint8_t now = metro_state(metro_droids[k]), was = metro.droid[k];
        const uint32_t ai = metro_ai(metro_droids[k]);
        metro.droid[k] = now;
        if (!metro.loaded || now || !was || !in_ram(ai)) continue;
        r->line[k] = psx_mod_read_byte(ai + 2);
        r->mood[k] = psx_mod_read_byte(ai + 4);
        ++r->talks[k];
    }
    if (memcmp(&before, r, sizeof before)) metro.dirty = 1;
}

/* Whether our droid may see challenge k (0 and 1 waves, 2 ox) as done. Two last
 * hits at once, or their player left: a recent one sees the scene. Otherwise the
 * orb waits for whoever talks to the droid. */
static int metro_ends(int k, int all) {
    const uint8_t bit = (uint8_t)(MT_WAVE1 << k);
    MetroRoom* r = &metro.room;
    const int me = spyro_mp_net_my_slot(), other = metro_other(bit);
    if (!all || (r->facts & bit)) {
        r->leads &= (uint8_t)~bit;
        metro.since[k] = metro.claimed[k] = 0;
        return (r->facts & bit) != 0;
    }
    if (!metro_company()) return 1;
    if (r->leads & bit) {
        if (other < 0 || other > me) {
            if (!metro.claimed[k]) metro.claimed[k] = metro_now();
            if (g_frame - metro.claimed[k] < 900) return 1;
            r->facts |= bit;                         /* our droid cannot award it, too far or on the ice */
        }
        r->leads &= (uint8_t)~bit;
        metro.dirty = 1;
    } else if (other >= 0) metro.since[k] = 0;
    else {
        if (!metro.since[k]) metro.since[k] = metro_now();
        const unsigned age = g_frame - metro.since[k];
        if (metro.struck[k] && g_frame - metro.struck[k] < 600 && age > 20u + 15u * (unsigned)me) {
            r->leads |= bit;
            metro.dirty = 1;
        } else if (age > 700) {
            r->facts |= bit;
            metro.dirty = 1;
        }
    }
    return 0;
}

/* The orb is there for whoever talks to it (0x8003A0D8). */
static void metro_offer(int droid, uint8_t bit) {
    const uint32_t ai = metro_ai(droid);
    const uint8_t flags = psx_mod_read_byte(W_LEVEL_FLAGS);
    if (!(metro.room.facts & bit) || (flags & bit) || metro_state(droid) || !in_ram(ai)) return;
    psx_mod_write_byte(W_LEVEL_FLAGS, flags | bit);
    psx_mod_write_byte(ai + 5, 0);
}

/* A saucer of the second wave leaves its place (0x8007D1F0). */
static void metro_release(int i) {
    const uint32_t m = metro_moby(i), ai = metro_ai(i), path = in_ram(ai) ? psx_mod_read_word(ai + 4) : 0;
    if (metro_state(i) != 0x10 || !in_ram(path)) return;
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 12 + 4 * c, psx_mod_read_word(path + 12 + 4 * c));
    psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_byte(m + 0x44, 0);
    psx_mod_write_byte(m + 0x45, 0);
    psx_mod_write_byte(m + 0x4A, 0x3C);
    psx_mod_write_byte(m + 0x4C, 0x3C);
    psx_mod_write_word(ai, 0);
    for (uint32_t o = 0x24; o <= 0x38; o += 4) psx_mod_write_word(ai + o, 0);
    psx_mod_write_word(path, (psx_mod_read_word(path) & 0xFFFFu) | 1u << 16);
    psx_mod_write_word(path + 8, (psx_mod_read_word(path + 8) & 0xFFFFu) | 1u << 16);
    psx_mod_write_byte(m + 0x48, 0);
    relink_bucket(m);
}

static void metro_saucers_tick(void) {
    MetroRoom* r = &metro.room;
    int falling[2] = {0, 0};
    for (int j = 0; j < MT_SAUCERS; ++j) {
        const int i = metro_saucers[j];
        const uint32_t m = metro_moby(i), ai = metro_ai(i);
        if (!(r->down >> j & 1)) {
            metro.hit[j] = 0;
            if (r->facts & MT_SECOND) metro_release(i);
            /* A snapshot can take it out of an attack with the ball still in its hands. */
            const uint32_t ball = in_ram(ai) ? psx_mod_read_word(ai + 0x3C) : 0;
            if (ball && (metro_state(i) < 0x28 || !in_ram(ball) || moby_type(ball) != MT_BALL || psx_mod_read_byte(ball + 0x48) >= 0x3C)) {
                if (in_ram(ball) && psx_mod_read_byte(ball + 0x48) < 0x3C) metro_ball_drop(ball);
                psx_mod_write_word(ai + 0x3C, 0);
            }
            continue;
        }
        if (gone_byte(m)) continue;
        if (!metro.hit[j]) metro.hit[j] = metro_now();
        /* It blows up here too, unless we have just arrived. */
        if (metro.tick < 120 || g_frame - metro.hit[j] > 60 || metro_state(i) == 0x10) {
            if (in_ram(ai)) metro_ball_drop(psx_mod_read_word(ai + 0x3C));
            moby_hide(i);
        } else {
            metro_strike(i, 0x10000u);
            ++falling[j > 2];                        /* its update adds it */
        }
    }
    const int n[2] = {metro_bits(r->down & MT_FIRST), metro_bits(r->down & (0xFFu & ~MT_FIRST))};
    const int ends[2] = {metro_ends(0, n[0] == 3), metro_ends(1, n[1] == 5)};
    metro_offer(MT_INVENTOR, MT_WAVE1);
    metro_offer(MT_INVENTOR, MT_WAVE2);
    const uint8_t flags = psx_mod_read_byte(W_LEVEL_FLAGS);
    const int k = flags & MT_WAVE1 ? 1 : 0;
    metro.claims = 0;
    const uint8_t bit = k ? MT_WAVE2 : MT_WAVE1;
    const uint32_t goal = k ? 5 : 3;
    if (flags & bit) {                               /* both waves are over */
        if (psx_mod_read_word(W_METRO_WAVE) == 1) psx_mod_write_word(W_METRO_WAVE, 0);
        return;
    }
    if (k && psx_mod_read_word(W_METRO_WAVE) == 1 && psx_mod_read_word(W_METRO_GOAL) == 3)
        psx_mod_write_word(W_METRO_WAVE, 0);         /* someone else ended the first */
    /* Whoever comes, or comes back after a death, joins the wave as it is. The
     * finisher's droid only looks while it counts. */
    const int claims = ends[k] && n[k] == (int)goal;
    metro.claims = (uint8_t)(claims && metro_company());
    if (!psx_mod_read_word(W_METRO_WAVE) && (claims || (metro_arena() && (k ? r->facts & MT_SECOND : n[0])))) {
        psx_mod_write_word(W_METRO_WAVE, 1);
        psx_mod_write_word(W_METRO_GOAL, goal);
    }
    if (psx_mod_read_word(W_METRO_WAVE) != 1 || psx_mod_read_word(W_METRO_GOAL) != goal) return;
    int score = n[k] - falling[k];
    /* Until one finisher is chosen. Those falling here add theirs this very tick,
     * and the droid looks after saucers 19 and 25 do. */
    if (n[k] == (int)goal && !ends[k] && score > 0) --score;
    psx_mod_write_word(W_METRO_SCORE, (uint32_t)score);
}

static int metro_bomb_ok(uint32_t m) {
    return in_ram(m) && moby_type(m) == MT_BOMB && !gone_byte(m) && in_ram(psx_mod_read_word(m));
}

static uint32_t metro_dynamic_end(void) {
    const uint32_t end = psx_mod_read_word(W_SPAWN_LIMIT);
    return in_ram(end) && end > metro_moby(g_count) && end < metro_moby(g_count + 400) ? end : metro_moby(g_count);
}

/* The entry of a flying bomb. One that is new here takes the number of our ox's throw. */
static int metro_bomb_entry(uint32_t m) {
    int free = 7;
    for (int k = 7; k >= 0; --k) {
        if (metro.bomb[k].moby == m) return k;
        if (!metro.bomb[k].moby) free = k;
    }
    metro.bomb[free].moby = m;
    metro.bomb[free].id = metro.id;
    metro.bomb[free].step = 0;
    metro.bomb[free].born = metro_now();
    metro.seen[metro.seen_n++ & 7] = metro.id;
    return free;
}

/* Bombs our Spyro has just blown back: only his flame brings state 1 (0x8007A430).
 * And those that blow up: each client only tests them against its own Spyro. */
static void metro_bombs_sample(void) {
    MetroRoom* r = &metro.room;
    for (int k = 0; k < 8; ++k) {
        const uint32_t m = metro.bomb[k].moby;
        if (m && (!metro_bomb_ok(m) || !psx_mod_read_byte(m + 0x49))) metro.bomb[k].moby = 0;
    }
    const uint32_t end = metro_dynamic_end();
    for (uint32_t m = metro_moby(g_count); m < end && psx_mod_read_byte(m + 0x48) != 0xFF; m += W_MOBY) {
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (!metro_bomb_ok(m) || state > 3 || !psx_mod_read_byte(m + 0x49)) continue;   /* still in the dispenser, or a shadow */
        const int k = metro_bomb_entry(m);
        const uint8_t step = state < 2 ? state : 2;
        if (step <= metro.bomb[k].step) continue;
        metro.bomb[k].step = step;
        const uint32_t ai = psx_mod_read_word(m);
        for (uint32_t c = 0; c < 3; ++c) {
            (step == 1 ? r->kick : r->burst)[c] = rd(m + 12 + 4 * c);
            if (step == 1) r->kick[3 + c] = rd(ai + 0x0C + 4 * c);
        }
        if (step == 1) {
            ++r->kicks;
            r->kick_id = metro.bomb[k].id;
            metro.ours = metro_now();
        } else {
            ++r->bursts;
            r->burst_id = metro.bomb[k].id;
        }
        metro.dirty = 1;
    }
}

/* Our copy of someone else's bomb. The network's delay can put them far apart. */
static int metro_bomb_of(uint8_t id) {
    for (int k = 0; k < 8; ++k)
        if (metro_bomb_ok(metro.bomb[k].moby) && metro.bomb[k].id == id && psx_mod_read_byte(metro.bomb[k].moby + 0x49)) return k;
    return -1;
}

static void metro_burst(const MetroRoom* in) {
    const int k = metro_bomb_of(in->burst_id);
    if (k < 0 || metro.bomb[k].step == 2 || psx_mod_read_byte(metro.bomb[k].moby + 0x48) > 1) return;
    const uint32_t m = metro.bomb[k].moby;
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 12 + 4 * c, (uint32_t)in->burst[c]);
    psx_mod_write_byte(m + 0x48, 2);
    relink_bucket(m);
    metro.bomb[k].step = 2;
}

/* Someone else blew one back: ours goes the same way, or one appears for it. */
static void metro_kick(const MetroRoom* in) {
    if (metro_state(MT_OX) >= 0x80) return;
    int k = metro_bomb_of(in->kick_id);
    if (k >= 0 && metro.bomb[k].step == 1) return;   /* both of us blew at it */
    if (k >= 0 && metro.bomb[k].step == 2) k = -1;
    const uint32_t m = k >= 0 ? metro.bomb[k].moby : moby_spawn(MT_BOMB, metro_moby(MT_DISPENSER));
    if (!m) return;
    const uint32_t ai = psx_mod_read_word(m);
    for (uint32_t c = 0; c < 3; ++c) {
        psx_mod_write_word(m + 12 + 4 * c, (uint32_t)in->kick[c]);
        psx_mod_write_word(ai + 0x0C + 4 * c, (uint32_t)in->kick[3 + c]);
    }
    psx_mod_write_word(ai + 4, 0x258);
    psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_word(m + 0x54, 0);
    psx_mod_write_byte(m + 0x4C, 0x20);
    psx_mod_write_byte(m + 0x49, 1);
    psx_mod_write_byte(m + 0x48, 1);
    relink_bucket(m);
    k = metro_bomb_entry(m);
    metro.bomb[k].id = metro.seen[(metro.seen_n - 1) & 7] = in->kick_id;
    metro.bomb[k].step = 1;
    metro.theirs = metro_now();
}

/* Who decides when the ox throws: the first player beside it whose ox does. */
static int metro_ox_lead(void) {
    int next = -1;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        const int at = slot == spyro_mp_net_my_slot() ? metro.room.near :
            metro_here(slot) && metro.threw[slot] && g_frame - metro.threw[slot] < 900 ? metro.peer[slot].near : 0;
        if (at == 1) return slot;
        if (at && next < 0) next = slot;
    }
    return next;
}

/* Whoever leads the ox tells which bombs are rolling. */
static void metro_rolls(void) {
    MetroRoom* r = &metro.room;
    r->rolls = 0;
    if (r->near != 1) return;
    for (int k = 0; k < 8 && r->rolls < 2; ++k) {
        const uint32_t m = metro.bomb[k].moby;
        if (!metro_bomb_ok(m) || metro.bomb[k].step || psx_mod_read_byte(m + 0x48) || !psx_mod_read_byte(m + 0x49) ||
            g_frame - metro.bomb[k].born < 24) continue;
        const uint32_t ai = psx_mod_read_word(m);
        int32_t* at = r->roll[r->rolls];
        for (uint32_t c = 0; c < 3; ++c) { at[c] = rd(m + 12 + 4 * c); at[3 + c] = rd(ai + 0x0C + 4 * c); }
        at[6] = rd(ai + 4);
        at[7] = psx_mod_read_byte(m + 0x49);
        r->roll_id[r->rolls++] = metro.bomb[k].id;
    }
}

/* A bomb that was already rolling when we came, or whose throw our ox has missed. */
static void metro_roll(const MetroRoom* in, int k) {
    const uint8_t id = in->roll_id[k];
    for (int i = 0; i < 8; ++i) if (metro.seen[i] == id) return;
    if (metro_state(MT_OX) >= 0x80 || (metro.id == id && metro.thrown && g_frame - metro.thrown < 70)) return;
    const uint32_t m = moby_spawn(MT_BOMB, metro_moby(MT_DISPENSER));
    if (!m) return;
    const uint32_t ai = psx_mod_read_word(m);
    for (uint32_t c = 0; c < 3; ++c) {
        psx_mod_write_word(m + 12 + 4 * c, (uint32_t)in->roll[k][c]);
        psx_mod_write_word(ai + 0x0C + 4 * c, (uint32_t)in->roll[k][3 + c]);
    }
    psx_mod_write_word(ai + 4, (uint32_t)in->roll[k][6]);
    psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_word(m + 0x54, 0);
    psx_mod_write_byte(m + 0x4C, 0x20);
    psx_mod_write_byte(m + 0x49, (uint8_t)in->roll[k][7]);
    psx_mod_write_byte(m + 0x48, 0);
    relink_bucket(m);
    const int e = metro_bomb_entry(m);
    metro.bomb[e].id = metro.seen[(metro.seen_n - 1) & 7] = id;
}

static void metro_ox_tick(void) {
    MetroRoom* r = &metro.room;
    const uint32_t m = metro_moby(MT_OX), ai = metro_ai(MT_OX), feed = metro_ai(MT_DISPENSER);
    const uint8_t state = metro_state(MT_OX);
    /* The Logistics Droid looks at this link (0x8007CD50). Only an ox is a prize. */
    const uint32_t droid = metro_ai(MT_LOGISTICS);
    const int ends = metro_ends(2, r->hits >= 5);
    if (in_ram(droid)) psx_mod_write_word(droid + 0x34, ends || !metro_company() ? MT_OX : MT_LOGISTICS);
    metro_offer(MT_LOGISTICS, MT_HERD);
    const int64_t dx = rd(W_SPYRO_ADDR) - rd(m + 12), dy = rd(W_SPYRO_ADDR + 4) - rd(m + 16);
    const int near = state < 0x80 && dx * dx + dy * dy < (int64_t)16000 * 16000;   /* it stands still further away */
    /* Whoever was here first leads: someone who comes must not change its rhythm. */
    const uint8_t post = r->near;
    if (!near) r->near = 0;
    else if (!r->near) r->near = metro_ox_lead() < 0 ? 1 : 2;
    if (r->near) r->near = metro_ox_lead() == spyro_mp_net_my_slot() ? 1 : 2;
    if (post != r->near) metro.dirty = 1;
    const uint8_t was = metro.ox;
    metro.ox = state;
    if (state >= 0x80 || !in_ram(ai) || !in_ram(feed)) return;
    /* Hits we have not seen: the last one falls on it, the others are only taken off. */
    const int hits = 5 - rd(ai + 8);
    if (state != 4 && hits < r->hits) {
        if (r->hits - hits > 1) psx_mod_write_word(ai + 8, (uint32_t)(6 - r->hits));
        if (state != 3) metro_strike(MT_OX, 0x10000000u);
        return;
    }
    if (state == 1 && was != 1) {
        r->beat = psx_mod_read_byte(feed + 0x0C);
        ++r->throws;
        const int leads = near ? metro_ox_lead() : -1;
        const int mine = leads < 0 || leads == spyro_mp_net_my_slot();
        metro.id = (uint8_t)((mine ? spyro_mp_net_my_slot() : leads) << 5 | ((mine ? r->throws : metro.peer[leads].throws) & 31));
        metro.thrown = metro_now();
        metro.dirty = 1;
    }
    const int lead = near ? metro_ox_lead() : -1;
    if (state) return;
    if (lead < 0 || lead == spyro_mp_net_my_slot()) {
        if (rd(ai) > 0x3C) psx_mod_write_word(ai, 0x3C);
        return;
    }
    /* Its cycle is as long as the leader's: answering late once would leave it late for ever. */
    if (!metro.call || g_frame - metro.call > 12) { psx_mod_write_word(ai, MT_WAIT); return; }
    psx_mod_write_word(feed + 0x0C, metro.peer[lead].beat);
    psx_mod_write_word(ai, 1);
    if (metro_state(MT_DISPENSER) == 0x63) metro.call = 0;
}

/* Takes our copy of a lift where theirs went, without driving our Spyro (state 2).
 * It stops over someone who stands below, so it may have to wait. */
static void metro_lift_follow(int k) {
    const uint32_t ai = metro_ai(37 + k), at = metro_moby(37 + k) + 0x48;
    const uint8_t state = psx_mod_read_byte(at);
    if (!metro.want[k] || !in_ram(ai) || (state && state != 4)) return;
    if (metro.want[k] - 1 == (psx_mod_read_byte(ai + 0x17) != 0)) { metro.want[k] = 0; return; }
    psx_mod_write_byte(at, 0);
    metro.moved[k] = metro_now();
    metro_strike(37 + k, 0x100000u);
}

/* An empty lift comes down by itself for a Spyro below it (0x8007FC18). Not while
 * another one stands on it: no state above 3 is looked at. */
static void metro_lifts_tick(const SpyroMpPeer* peers, int n) {
    for (int k = 0; k < MT_LIFTS; ++k) {
        const uint32_t m = metro_moby(37 + k);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        int busy = 0;
        for (int i = 0; i < n; ++i) {
            int32_t at[3];
            if (!metro_here(peers[i].slot)) continue;
            memcpy(at, peers[i].cur.block, sizeof at);
            const int64_t dx = rd(m + 12) - at[0], dy = rd(m + 16) - at[1];
            busy |= dx * dx + dy * dy < (int64_t)1300 * 1300 && at[2] > rd(m + 20) - 200 && at[2] < rd(m + 20) + 1500;
        }
        busy &= rd(W_SPYRO_ADDR + 8) + 0x258 < rd(m + 20);
        if (busy && !state) psx_mod_write_byte(m + 0x48, 4);
        if (!busy && state == 4) psx_mod_write_byte(m + 0x48, 0);
        metro_lift_follow(k);
    }
}

/* An orb someone else won: our droid has nothing more to ask, as after its own
 * thanks. From line 5 the Inventor offers the second wave (0x8007D1A4). */
static void metro_orbs_tick(void) {
    const uint8_t given = psx_mod_read_byte(W_LEVEL_FLAGS_GIVEN), next = psx_mod_read_byte(W_METRO_ORBS) & 15 & (uint8_t)~given;
    uint8_t done = 0;
    for (int b = 0; b < 4; ++b) {
        const int droid = b == 3 ? MT_LOGISTICS : MT_INVENTOR;
        const uint32_t ai = metro_ai(droid);
        if (!(next & (1u << b)) || metro_state(droid) || !in_ram(ai) || psx_mod_read_byte(ai + 5) == 2) continue;
        const uint8_t line = psx_mod_read_byte(ai + 2);
        done |= (uint8_t)(1u << b);
        psx_mod_write_byte(ai + 5, b == 3 ? 0xFF : 0);
        if (b == 0 && !line) psx_mod_write_byte(ai + 2, 1);
        if (b == 1 && line < 3) psx_mod_write_byte(ai + 2, 5);
        if (b == 2) psx_mod_write_byte(ai + 2, 6);
        if (b == 3) psx_mod_write_byte(ai + 2, 5);
    }
    if (!done) return;
    psx_mod_write_byte(W_LEVEL_FLAGS, psx_mod_read_byte(W_LEVEL_FLAGS) | done);
    psx_mod_write_byte(W_LEVEL_FLAGS_GIVEN, given | done);
}

static void metro_send(void) {
    metro.room.tag = 'V';
    metro.room.level = W_METROPOLIS;
    metro_rolls();
    if (spyro_mp_net_send_msg(&metro.room, sizeof metro.room)) metro.dirty = 0;
}

static void metro_idle_send(void) {
    if (!metro_active() || !metro.loaded || metro.base != g_base) return;
    metro_sample();
    if (metro.room.near) { metro.room.near = 0; metro.dirty = 1; }   /* our ox is stopped */
    if (metro.dirty || g_frame % 15 == 0) metro_send();
}

static void metro_reload(void) {
    if (metro.reload) return;
    metro.reload = 1;
    metro.room.leads = metro.room.near = 0;
    if (metro.room.tag) spyro_mp_net_send_msg(&metro.room, sizeof metro.room);
}

static void metro_receive(const uint8_t* msg, int from) {
    MetroRoom in, *r = &metro.room;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    const MetroRoom old = metro.peer[from];
    const int known = metro.heard[from] != 0, here = metro.loaded && metro.base == g_base;
    metro.peer[from] = in;
    metro.heard[from] = metro_now();
    if (in.throws != old.throws || (in.near && !old.near)) metro.threw[from] = metro_now();
    if (here && known) {
        if (in.kicks != old.kicks) metro_kick(&in);
        if (in.bursts != old.bursts) metro_burst(&in);
        if (in.throws != old.throws && metro_ox_lead() == from) metro.call = metro_now();
        if (metro.room.near == 2 && metro_ox_lead() == from)
            for (int k = 0; k < in.rolls && k < 2; ++k) metro_roll(&in, k);
        for (int k = 0; k < MT_DROIDS; ++k) {
            const uint32_t ai = metro_ai(metro_droids[k]);
            if (in.talks[k] == old.talks[k] || metro_state(metro_droids[k]) || !in_ram(ai) || psx_mod_read_byte(ai + 5) == 2) continue;
            psx_mod_write_byte(ai + 2, in.line[k]);
            psx_mod_write_byte(ai + 4, in.mood[k]);
        }
    }
    if (here)
        for (int k = 0; k < MT_LIFTS; ++k) if (!known || in.trip[k] != old.trip[k]) metro.want[k] = (uint8_t)(1 + (in.floors >> k & 1));
    r->facts |= in.facts;
    r->down |= in.down;
    if (in.hits > r->hits && in.hits <= 5) r->hits = in.hits;
}

/* We left the room: nobody else will end what our droids were kept from seeing. */
static void metro_leave(void) {
    if (metro.loaded && !metro.reload && metro.base == psx_mod_read_word(W_MOBYS_PTR) &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_METROPOLIS && psx_mod_read_word(W_LEVEL_TICK) >= metro.tick) {
        const uint32_t droid = psx_mod_read_word(metro.base + MT_LOGISTICS * W_MOBY);
        const uint32_t ox = psx_mod_read_word(metro.base + MT_OX * W_MOBY);
        if (in_ram(droid)) psx_mod_write_word(droid + 0x34, MT_OX);
        if (in_ram(ox) && rd(ox) > 0x3C) psx_mod_write_word(ox, 0x3C);
        const int k = psx_mod_read_byte(W_LEVEL_FLAGS) & MT_WAVE1 ? 1 : 0;
        const uint8_t wave = k ? 0xFFu & ~MT_FIRST : MT_FIRST;
        if ((metro.room.down & wave) == wave && psx_mod_read_word(W_METRO_WAVE) == 1)
            psx_mod_write_word(W_METRO_SCORE, k ? 5 : 3);
    }
    memset(&metro, 0, sizeof metro);
}

static void metro_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    metro.present = 1u << me->slot;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_METROPOLIS) metro.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(metro.present & (1u << slot))) metro.heard[slot] = 0;
    if (metro.reload || metro.base != g_base || tick < metro.tick) {
        const MetroRoom old = metro.room;
        if (!metro_company()) memset(&metro.room, 0, sizeof metro.room);   /* the native checkpoint decides */
        metro.room.kicks = old.kicks;                /* the others compare these with the last ones they saw */
        metro.room.bursts = old.bursts;
        metro.room.throws = old.throws;
        memcpy(metro.room.trip, old.trip, sizeof old.trip);
        memcpy(metro.room.talks, old.talks, sizeof old.talks);
        metro.room.leads = metro.room.near = 0;
        metro.reload = metro.loaded = 0;
        memset(metro.hit, 0, sizeof metro.hit);
        memset(metro.struck, 0, sizeof metro.struck);
        memset(metro.since, 0, sizeof metro.since);
        memset(metro.claimed, 0, sizeof metro.claimed);
        memset(metro.bomb, 0, sizeof metro.bomb);
        memset(metro.lift, 0, sizeof metro.lift);
        memset(metro.moved, 0, sizeof metro.moved);
        memset(metro.want, 0, sizeof metro.want);
        memset(metro.droid, 0, sizeof metro.droid);
        metro.ours = metro.theirs = metro.call = 0;
        metro.ox = 0;
        metro.base = g_base;
    }
    metro.tick = tick;
    if (tick < 5) return;
    metro_sample();
    metro_bombs_sample();
    metro_saucers_tick();
    metro_ox_tick();
    metro_lifts_tick(peers, n);
    metro_orbs_tick();
    metro.loaded = 1;
    if (n && (metro.dirty || g_frame % 20 == 0)) metro_send();
}

static uint32_t metro_on_ai_len(int i, uint32_t m, uint32_t type, uint32_t len) {
    (void)i;
    (void)m;
    return (uint32_t)metro_ai_len(type, (int)len);
}

static int metro_init(openpete_mod_t* self) { return g_mp_api->override_addr(self, 0x8001BA20u, metro_distance); }

static int metro_awarded(void) { return psx_mod_read_byte(W_METRO_ORBS); }

static void metro_on_leave(unsigned why) {
    (void)why;
    metro_leave();
}

static void metro_paused(uint32_t state) {
    if (state == 1 || state == 4) metro_idle_send();
}

static int metro_on_receive(const Packet* p) {
    if (!room_packet(p, W_METROPOLIS, sizeof(MetroRoom))) return 0;
    if (metro_active()) metro_receive(p->msg, p->from);
    return 1;
}

static void metro_on_tick(const Tick* t) {
    if (metro_active()) metro_tick(t->me, t->peers, t->n_peers);
}

const LevelModule metropolis_level = {
    .id = W_METROPOLIS,
    .leave = metro_on_leave,
    .paused = metro_paused,
    .receive = metro_on_receive,
    .tick = metro_on_tick,
    .awarded = metro_awarded,
    .init = metro_init,
    .reload = metro_reload,
    .ai_len = metro_on_ai_len,
    .local_actor = metro_local,
    .held = metro_held,
    .keeps = metro_counts,
};
