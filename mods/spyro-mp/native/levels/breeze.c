/* Breeze Harbor. The trolley, the catapult and the two reward NPCs act on the
 * local Spyro without checking who used them, so each client runs its own.
 * This message carries what they share: the mines destroyed, who destroyed
 * the last one, and the fires each player lit. */
#include "../world/level.h"

enum { BZ_TROLLEY = 26, BZ_SHIP = 27, BZ_BOAT = 37, BZ_SHIP_GUARD = 22, BZ_FISHER = 99, BZ_GOGGLE = 100 };
enum { BZ_MINES = 8, BZ_FIRES = 6, BZ_GEARS = 1, BZ_MINED = 2 }; /* the last two: orb bits */
#define W_BREEZE_ORBS  (W_LEVEL_ORBS + 12)
#define W_BREEZE_FLAGS 0x80067148u /* the same bits: objective done */
#define W_BREEZE_LEFT  0x80067084u /* mines left; Goggle rewards at 0 */

typedef struct {
    uint8_t tag, level;
    uint8_t mines;            /* bit per breeze_mines entry: destroyed in this visit */
    uint8_t rank, winner;     /* player who destroyed the last one */
    uint8_t lit;              /* bit per breeze_fires entry: lit for good */
    uint8_t riding;           /* the sender is on the trolley */
    uint8_t lights[BZ_FIRES]; /* fires the sender lit, one count each */
} BreezeRoom;

static struct {
    BreezeRoom room;
    uint8_t seen[SPYRO_MP_MAX_PLAYERS][BZ_FIRES]; /* last lights count from each player */
    uint8_t known[SPYRO_MP_MAX_PLAYERS];
    uint8_t wanted;           /* fires to light here */
    uint8_t was_lit;
    uint16_t timer[BZ_FIRES];
    unsigned pulse[BZ_FIRES]; /* frame in which a peer's flame was passed on */
    unsigned riders[SPYRO_MP_MAX_PLAYERS]; /* on the trolley until this frame */
    unsigned full;            /* frame in which the last mine was seen gone */
    uint32_t base, tick;      /* load the actor state below belongs to */
    uint8_t phased, moved, dirty;
    uint32_t home[3], turn;   /* the trolley's own place while it shows a rider's */
} breeze;

static const uint8_t breeze_mines[BZ_MINES] = {7, 8, 12, 13, 89, 90, 93, 94};
static const uint8_t breeze_fires[BZ_FIRES] = {2, 10, 14, 19, 23, 24};
#define BZ_LASTING 0x32u /* 10, 23 and 24 never go out */
#define BZ_BOAT_FIRE 2   /* 14 goes out, but the airboats keep going */

static uint32_t breeze_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static int breeze_active(void) {
    return g_base && g_level == W_BREEZE && g_count > BZ_GOGGLE &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_BREEZE && spyro_mp_net_my_slot() >= 0;
}

static int breeze_local(int i, uint32_t type) {
    switch (type) {
    /* A gear counts only for the rider who takes it, and returns when that
     * ride fails. Once the orb is won they can go for everyone. */
    case 0x20: return !(psx_mod_read_byte(W_BREEZE_ORBS) & BZ_GEARS);
    /* A fire's AI +0 is its own flame. The whirlwind, the water, the ship and
     * the catapult follow the fires on every client. */
    case 0x17B: case 0x17D: case 0x400: case 0x405:
    /* The trolley, its signs and the obstacles on its track. */
    case 0x173: case 0x10C: case 0x171: case 0x172: case 0x16E: return 1;
    default: return i == BZ_FISHER || i == BZ_GOGGLE;
    }
}

/* Their removal travels in the message, with the player who earned it. */
static int breeze_mine(int i) {
    if (g_level != W_BREEZE) return -1;
    for (int k = 0; k < BZ_MINES; ++k) if (breeze_mines[k] == i) return k;
    return -1;
}

static void breeze_send(void) {
    breeze.room.tag = 'V';
    breeze.room.level = W_BREEZE;
    if (spyro_mp_net_send_msg(&breeze.room, sizeof breeze.room)) breeze.dirty = 0;
}

static void breeze_vote(unsigned rank, unsigned winner) {
    if (rank > breeze.room.rank || (rank == breeze.room.rank && winner < breeze.room.winner)) {
        breeze.room.rank = (uint8_t)rank;
        breeze.room.winner = (uint8_t)winner;
    }
}

static void breeze_receive(const uint8_t* msg, int from) {
    BreezeRoom in;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || in.rank > BZ_MINES || in.winner >= SPYRO_MP_MAX_PLAYERS) return;
    breeze.room.mines |= in.mines;
    if (in.rank) breeze_vote(in.rank, in.winner);
    breeze.room.lit |= in.lit & (BZ_LASTING | 1u << BZ_BOAT_FIRE);
    breeze.riders[from] = in.riding ? g_frame + 60 : 0;
    for (int k = 0; k < BZ_FIRES; ++k) {
        /* Whoever arrives late does not relight what already went out. */
        const uint8_t more = (uint8_t)(in.lights[k] - breeze.seen[from][k]);
        if (breeze.known[from] && more && more < 128) breeze.wanted |= (uint8_t)(1u << k);
        breeze.seen[from][k] = in.lights[k];
    }
    breeze.known[from] = 1;
}

static int breeze_lit(int k) { return psx_mod_read_byte(breeze_moby(breeze_fires[k]) + 0x49) != 0; }

/* What the ship's controller does to start (0x800817D0), with +0x49 = 2: the
 * way it already uses in the first second of a level, without the camera.
 * A flame or a kill here starts it in the native update instead. */
static void breeze_ship(unsigned lit) {
    const uint32_t m = breeze_moby(BZ_SHIP), ai = psx_mod_read_word(m);
    if ((lit & 0x30) != 0x30 || !in_ram(ai) || psx_mod_read_byte(m + 0x48) ||
        psx_mod_read_byte(breeze_moby(BZ_SHIP_GUARD) + 0x48) < 0x80) return;
    psx_mod_write_word(ai + 0x1C, 0);
    psx_mod_write_word(ai + 0x38, psx_mod_read_word(m + 0x14));
    psx_mod_write_byte(m + 0x49, 2);
    psx_mod_write_byte(m + 0x48, 1);
}

static void breeze_light(int k) {
    const uint32_t m = breeze_moby(breeze_fires[k]);
    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
    breeze.pulse[k] = g_frame;
}

static void breeze_fire_tick(void) {
    unsigned lit = 0;
    for (int k = 0; k < BZ_FIRES; ++k) {
        const uint32_t ai = psx_mod_read_word(breeze_moby(breeze_fires[k]));
        if (!in_ram(ai)) return;
        const uint16_t timer = rd16(ai + 4);
        if (breeze_lit(k)) {
            lit |= 1u << k;
            /* A new flame on a timed fire only winds its timer up again. */
            const int again = rd16(ai + 6) && timer > breeze.timer[k];
            if ((!(breeze.was_lit & (1u << k)) || again) &&
                (!breeze.pulse[k] || g_frame - breeze.pulse[k] > 10)) {
                ++breeze.room.lights[k];
                breeze.dirty = 1;
            }
        }
        breeze.timer[k] = timer;
    }
    breeze.was_lit = (uint8_t)lit;
    breeze.room.lit |= lit & BZ_LASTING;
    const int boats = psx_mod_read_byte(breeze_moby(BZ_BOAT) + 0x48);
    if (boats == 2) breeze.room.lit |= 1u << BZ_BOAT_FIRE;
    unsigned want = breeze.wanted;
    breeze.wanted = 0;
    if (g_frame % 30 == 0) {
        want |= breeze.room.lit & BZ_LASTING;
        if (!boats) want |= breeze.room.lit & (1u << BZ_BOAT_FIRE);
    }
    for (int k = 0; k < BZ_FIRES; ++k)
        if ((want & (1u << k)) && (!(lit & (1u << k)) || rd16(psx_mod_read_word(breeze_moby(breeze_fires[k])) + 6)))
            breeze_light(k);
        else want &= ~(1u << k);
    breeze_ship(lit | want);
}

static void breeze_mine_tick(const SpyroMpPeer* peers, int n) {
    const unsigned slot = (unsigned)spyro_mp_net_my_slot(), before = breeze.room.mines;
    unsigned present = 1u << slot;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_BREEZE) present |= 1u << peers[i].slot;
    for (int k = 0; k < BZ_MINES; ++k) {
        const uint32_t m = breeze_moby(breeze_mines[k]);
        if (despawned(m)) breeze.room.mines |= (uint8_t)(1u << k);
        /* State 0x63 is a local explosion, finished in the next update. */
        else if ((before & (1u << k)) && psx_mod_read_byte(m + 0x48) != 0x63) despawn_local(breeze_mines[k]);
    }
    const int gone = popcount8(breeze.room.mines);
    if (before != breeze.room.mines) {
        breeze_vote((unsigned)gone, slot);
        breeze.dirty = 1;
    }
    if (psx_mod_read_byte(W_BREEZE_ORBS) & BZ_MINED) {
        /* The counter held below is also what the HUD reads. A level entered
         * with the orb keeps its native 8. */
        if (psx_mod_read_word(W_BREEZE_LEFT) != BZ_MINES)
            psx_mod_write_word(W_BREEZE_LEFT, (uint32_t)(BZ_MINES - gone));
        return;
    }
    if (gone < BZ_MINES) breeze.full = 0;
    else if (!breeze.full) breeze.full = g_frame;
    /* One player takes the zap and the orb: the last to destroy a mine or,
     * if they have left, the lowest slot. Everyone else stays one short. */
    unsigned winner = breeze.room.winner;
    if (!(present & (1u << winner))) for (winner = 0; !(present & (1u << winner)); ++winner) {}
    const int hold = present != (1u << slot) && (!breeze.full || g_frame - breeze.full < 20 || winner != slot);
    psx_mod_write_word(W_BREEZE_LEFT, (uint32_t)(BZ_MINES - gone + hold));
}

/* The other player's orb also ends the objective here. Move the NPC on to the
 * line it has after the reward, or it would give the reward again. */
static void breeze_npc_tick(void) {
    const unsigned orbs = psx_mod_read_byte(W_BREEZE_ORBS) & (BZ_GEARS | BZ_MINED);
    const unsigned flags = psx_mod_read_byte(W_BREEZE_FLAGS);
    if (orbs & ~flags) psx_mod_write_byte(W_BREEZE_FLAGS, (uint8_t)(flags | orbs));
    for (int k = 0; k < 2; ++k) {
        const unsigned bit = 1u << k;
        const uint32_t m = breeze_moby(BZ_FISHER + k), ai = psx_mod_read_word(m);
        if (!(orbs & bit) || (breeze.phased & bit) || !in_ram(ai)) continue;
        breeze.phased |= (uint8_t)bit;
        const uint8_t after = k ? 1 : 2;
        if (psx_mod_read_byte(ai + 2) == after) continue;
        psx_mod_write_byte(ai + 2, after);
        psx_mod_write_byte(ai + 5, 0xFF);
    }
}

/* Before the native update: our trolley waits at its station. */
static void breeze_cart_home(void) {
    if (!breeze.moved) return;
    breeze.moved = 0;
    if (breeze_active() && breeze.base == g_base && !gone_byte(breeze_moby(BZ_TROLLEY)))
        moby_place(breeze_moby(BZ_TROLLEY), breeze.home, breeze.turn);
}

/* After it: while we do not need ours, draw it under a player who rides. */
static void breeze_cart_show(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t m = breeze_moby(BZ_TROLLEY);
    if (breeze.moved || moby_type(m) != 0x173 || gone_byte(m) || psx_mod_read_byte(m + 0x48) ||
        psx_mod_read_byte(m + 0x49) || psx_mod_read_word(W_LEVEL_TICK) < 30 ||
        dist2(me, rd(m + 12), rd(m + 16), rd(m + 20)) < 5000LL * 5000) return;
    for (int i = 0; i < n; ++i) {
        const SpyroMpPeer* p = &peers[i];
        if (p->cur.level != W_BREEZE || p->cur.game_state || p->slot >= SPYRO_MP_MAX_PLAYERS ||
            breeze.riders[p->slot] < g_frame) continue;
        double span = p->cur_time - p->prev_time, a;
        if (span < 1.0 / 120.0) span = 1.0 / 120.0;
        a = (spyro_mp_net_now() - p->cur_time) / span;
        a = a < 0 ? 0 : a > 1 ? 1 : a;
        uint32_t pos[3];
        for (int k = 0; k < 3; ++k) {
            int32_t from, to;
            memcpy(&from, p->prev.block + 4 * k, 4);
            memcpy(&to, p->cur.block + 4 * k, 4);
            pos[k] = (uint32_t)(int32_t)(from + (to - from) * a);
        }
        pos[2] -= 0x283; /* the seat, 0x8007F614 */
        for (int k = 0; k < 3; ++k) breeze.home[k] = psx_mod_read_word(m + 0x0C + 4u * (uint32_t)k);
        breeze.turn = psx_mod_read_word(m + 0x44);
        breeze.moved = 1;
        moby_place(m, pos, (breeze.turn & 0xFF000000u) | p->cur.block[0x0C] |
                     (uint32_t)p->cur.block[0x0D] << 8 | (uint32_t)p->cur.block[0x0E] << 16);
        return;
    }
}

static void breeze_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (breeze.base != g_base || tick < breeze.tick) {
        /* A new load of the actors. What the room did stays. */
        breeze.base = g_base;
        breeze.phased = breeze.moved = breeze.was_lit = 0;
        memset(breeze.timer, 0, sizeof breeze.timer);
        memset(breeze.pulse, 0, sizeof breeze.pulse);
    }
    breeze.tick = tick;
    if (tick < 5) return;
    breeze_fire_tick();
    breeze_mine_tick(peers, n);
    breeze_npc_tick();
    const uint8_t riding = psx_mod_read_byte(breeze_moby(BZ_TROLLEY) + 0x49) == 2;
    if (riding != breeze.room.riding) breeze.dirty = 1;
    breeze.room.riding = riding;
    if (n && (breeze.dirty || g_frame % (breeze.full && g_frame - breeze.full < 60 ? 4 : 20) == 0)) breeze_send();
    breeze_cart_show(me, peers, n);
}

/* The HUD (0x800711D0) shows 8 minus the counter, which is held one too high
 * while someone else is here. Give it the mines left. */
void spyro_mp_breeze_hud(CPUState* cpu) {
    if (!breeze_active() || !breeze.room.tag || (psx_mod_read_byte(W_BREEZE_ORBS) & BZ_MINED)) {
        g_mp_api->base(cpu);
        return;
    }
    const uint32_t left = psx_mod_read_word(W_BREEZE_LEFT);
    psx_mod_write_word(W_BREEZE_LEFT, (uint32_t)(BZ_MINES - popcount8(breeze.room.mines)));
    g_mp_api->base(cpu);
    psx_mod_write_word(W_BREEZE_LEFT, left);
}

/* The flames of fires 2, 10, 14 and 19, and the water of controller 25. */
static int breeze_local_anim(uint32_t id) { return (id >= 1 && id <= 4) || id == 7; }

static int breeze_awarded(void) { return psx_mod_read_byte(W_BREEZE_ORBS); }

static void breeze_reset(void) { memset(&breeze, 0, sizeof breeze); }

static void breeze_leave(unsigned why) {
    (void)why;
    breeze_reset();
}

static void breeze_paused(uint32_t state) {
    (void)state;
    if (breeze.room.tag && g_frame % 20 == 0) breeze_send();
}

static int breeze_on_receive(const Packet* p) {
    if (!room_packet(p, W_BREEZE, sizeof(BreezeRoom))) return 0;
    if (breeze_active()) breeze_receive(p->msg, p->from);
    return 1;
}

static void breeze_on_tick(const Tick* t) {
    if (breeze_active()) breeze_tick(t->me, t->peers, t->n_peers);
}

static int breeze_own_removal(int i) { return breeze_mine(i) >= 0; }

static unsigned breeze_send_rule(int i, uint32_t m, uint32_t type, int slot) {
    (void)type;
    (void)slot;
    return breeze_mine(i) >= 0 && psx_mod_read_byte(m + 0x48) == 0x63 ? SEND_NEVER : 0; /* exploding: goes in the message */
}

static int breeze_refuse(const Snapshot* s) {
    return breeze_mine(s->index) >= 0 && (s->src[0x48] == 0x63 || psx_mod_read_byte(s->moby + 0x48) == 0x63);
}

static int breeze_moby_word(const Snapshot* s, uint32_t off, uint32_t* word) {
    (void)word;
    return off != 0x18 || breeze_mine(s->index) < 0; /* only its attacker's hit counts */
}

const LevelModule breeze_level = {
    .id = W_BREEZE,
    .reset = breeze_reset,
    .leave = breeze_leave,
    .paused = breeze_paused,
    .before_update = breeze_cart_home,
    .receive = breeze_on_receive,
    .tick = breeze_on_tick,
    .awarded = breeze_awarded,
    .local_actor = breeze_local,
    .local_anim = breeze_local_anim,
    .own_removal = breeze_own_removal,
    .send_rule = breeze_send_rule,
    .refuse = breeze_refuse,
    .moby_word = breeze_moby_word,
};
