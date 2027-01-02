/* Magma Cone. Hunter, Chedda, Bippo and the volcano's lid lock, film, zap and
 * reload the local Spyro, so each client runs its own. This message carries
 * what they share: the lid, the orb results, the Lava Monsters shot down in
 * the current attempt, and the round of whoever plays against Hunter. The
 * others see a copy of that round, and what they catch counts for it. The zap
 * and the reward scene of both challenges are for whoever ends them. */
#include "levels.h"

enum { MG_LID = 12, MG_MONSTER = 13, MG_MONSTERS = 12, MG_HUNTER = 34, MG_CRYSTAL = 35, MG_CRYSTALS = 3,
       MG_SHAPER = 4, MG_SHAPERS = 3, MG_ROCK = 0x57 /* type */, MG_FAUN = 7, MG_FAUNS = 4, MG_CHEDDA = 43, MG_BIPPO = 44 };
enum { MG_KEPT = 1 + MG_CRYSTALS + MG_MONSTERS };   /* Hunter, his crystals, the monsters */
enum { MG_LEAD_ROUND = 1, MG_LEAD_PARTY = 2, MG_LEAD_LID = 4,
       MG_LAST_SHOT = 8 };        /* shot the last monster of the attempt */
enum { MG_WON_ROUND = 1, MG_WON_FINAL = 2, MG_WON_PARTY = 4, MG_CLOSED = 8 }; /* facts; the first three as in W_MAGMA_FLAGS */
#define MG_SHOWN 0x70u            /* a state the native updates ignore */
#define MG_MIND  0x54             /* AI bytes kept of Hunter and the crystals */
#define W_MAGMA_ORBS   (W_LEVEL_ORBS + 17)
#define W_MAGMA_TALISMAN (W_TALISMANS + 17)
#define W_MAGMA_FLAGS  0x80067148u /* orbs won; 0x8003A0D8 forces the line of one set here and not in the next */
#define W_MAGMA_GIVEN  0x80066FF0u /* orbs handed over since the level loaded */
#define W_MAGMA_ROUND  0x80066F30u /* a round against Hunter is on */
#define W_MAGMA_SCORE  0x80066FECu
#define W_MAGMA_RIVAL  0x80067084u
#define W_MAGMA_FINAL  0x8006ABF9u /* the round goes to 15 */
#define W_MAGMA_PARTY  0x8006ABF8u /* Party Crashers accepted */
#define W_MAGMA_ALIVE  0x80067088u
#define W_MAGMA_HIT    0x10100000u

typedef struct {
    int32_t pos[3];
    uint8_t turn[4], anim[5], glow;   /* moby +0x44, +0x3C and +0x4C */
    uint8_t state, zone, step;        /* +0x48, +0x52 and +0x49 */
} MagmaPose;

typedef struct {
    uint8_t tag, level;
    uint8_t facts;                /* bits that are only ever added */
    uint8_t leads;                /* bit per MG_LEAD_* */
    uint8_t resume;               /* what a reloading leader had and its checkpoint takes up again */
    uint8_t attempt;              /* at Party Crashers */
    uint16_t dead;                /* monsters shot down in it */
    uint8_t film;                 /* fauns whose scene the sender is watching */
    uint8_t final, score, rival;
    uint8_t caught[MG_CRYSTALS];  /* the leader's crystals this client reached */
    uint8_t face[3], faces[3];    /* Hunter, Chedda, Bippo: where each looked last; how many conversations */
    uint8_t crown;                /* the leader's last crystal: count << 4 | slot that caught it */
    uint8_t drops;                /* rounds the sender left by dying */
    MagmaPose pose[1 + MG_CRYSTALS];
} MagmaRoom;

static struct {
    MagmaRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint8_t known[SPYRO_MP_MAX_PLAYERS], fresh[SPYRO_MP_MAX_PLAYERS];
    uint8_t caught[SPYRO_MP_MAX_PLAYERS][MG_CRYSTALS]; /* already played */
    uint32_t base, tick;          /* load the actor state below belongs to */
    unsigned present;
    uint8_t loaded, reload, dirty, shared; /* shared: someone else was here during this visit */
    uint8_t kept, follow, helping; /* body and mind are valid; we show someone's round; we fight for someone's party */
    uint8_t closer;               /* we closed the lid and Bippo has not called us yet */
    unsigned orphan;              /* since when nobody leads the party we help in */
    int leader;                   /* whose round we show */
    uint8_t drops;                /* their count when we started to */
    uint16_t arena;               /* slots alive among the crystals */
    unsigned widowed;             /* since when that round has nobody */
    uint8_t puff[MG_CRYSTALS], step[MG_CRYSTALS], shown[MG_CRYSTALS]; /* ticks of the trail, then left of the eruption; last pose played */
    uint32_t vent[MG_CRYSTALS][3];/* where it erupts */
    uint8_t shooter;              /* we shot the last monster of this attempt */
    unsigned held;                /* since when our Chedda waits to hear who did */
    uint8_t owed;                 /* orb a partner is about to be thanked for, */
    int owed_to;                  /* which partner */
    unsigned owed_at;             /* and since when */
    uint8_t crowned[SPYRO_MP_MAX_PLAYERS]; /* already played */
    uint8_t final;                /* our own W_MAGMA_FINAL while we show someone's round */
    uint8_t body[MG_KEPT][W_MOBY], mind[1 + MG_CRYSTALS][MG_MIND];
    unsigned struck[MG_MONSTERS], reached[MG_CRYSTALS], filming[MG_FAUNS];
    unsigned frozen[MG_SHAPERS];  /* since when a faun has it frozen */
    uint8_t talking;              /* NPCs in a conversation of ours on the last tick */
} magma;

static uint32_t magma_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static uint8_t magma_byte(int i, uint32_t off) { return psx_mod_read_byte(magma_moby(i) + off); }

static int magma_actor(int k) { return k <= MG_CRYSTALS ? MG_HUNTER + k : MG_MONSTER + k - 1 - MG_CRYSTALS; }

static int magma_active(void) {
    return g_base && g_level == W_MAGMA && g_count > 175 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_MAGMA && spyro_mp_net_my_slot() >= 0;
}

static int magma_local(int i, uint32_t type) {
    /* 0x400: the vents only look at the local Spyro and throw it.
     * MG_ROCK: it takes its aim on the tick the faun throws it. A copy that arrives
     * already in the air falls short, and its despawn takes the good one away. */
    return type == 0x400 || type == MG_ROCK || i == MG_LID || i == MG_CHEDDA || i == MG_BIPPO ||
           (i >= MG_MONSTER && i < MG_MONSTER + MG_MONSTERS) || (i >= MG_HUNTER && i < MG_CRYSTAL + MG_CRYSTALS);
}

static int magma_here(int slot) {
    return slot != spyro_mp_net_my_slot() && (magma.present & (1u << slot)) && magma.heard[slot] &&
           g_frame - magma.heard[slot] < 360;
}

/* Someone else who leads `bit`, or -1. For a round against Hunter, two claims
 * can cross: the lower slot keeps it. A party can have several hosts. */
static int magma_other(uint8_t bit) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (magma_here(slot) && ((magma.peer[slot].leads | magma.peer[slot].resume) & bit)) return slot;
    return -1;
}

/* Who shot the last monster, or -1. */
static int magma_shooter(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (magma_here(slot) && (magma.peer[slot].leads & MG_LAST_SHOT) && magma.peer[slot].attempt == magma.room.attempt)
            return slot;
    return -1;
}

/* Party Crashers belongs to the room: it lasts while anyone else is here. */
static int magma_company(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (magma_here(slot)) return 1;
    return 0;
}

static int magma_party(void) {
    const uint8_t c = magma_byte(MG_CHEDDA, 0x49);
    /* +0x49: 1 and 2 since we accepted, 0 again while Chedda waits to thank us. */
    return !magma.helping && psx_mod_read_byte(W_MAGMA_PARTY) && !(psx_mod_read_byte(W_MAGMA_FLAGS) & MG_WON_PARTY) &&
           (c <= 2 || magma.held);
}

static int magma_down(int j) {
    const uint32_t m = magma_moby(MG_MONSTER + j);
    return gone_byte(m) || psx_mod_read_byte(m + 0x48) == 5;
}

/* ---- the actors as the level loaded them ---- */

static void magma_keep(void) {
    for (int k = 0; k < MG_KEPT; ++k) {
        const uint32_t m = magma_moby(magma_actor(k)), ai = psx_mod_read_word(m);
        if (!in_ram(ai)) return;
        for (uint32_t off = 0; off < W_MOBY; ++off) magma.body[k][off] = psx_mod_read_byte(m + off);
        for (uint32_t off = 0; off < MG_MIND && k <= MG_CRYSTALS; ++off) magma.mind[k][off] = psx_mod_read_byte(ai + off);
    }
    magma.kept = 1;
}

/* Back to where it was when the level loaded, links excepted. */
static void magma_rest(int k) {
    const uint32_t m = magma_moby(magma_actor(k)), ai = psx_mod_read_word(m);
    const uint8_t* body = magma.body[k];
    if (!magma.kept || !in_ram(ai) || body[0x48] >= 0xFDu) return;
    const int gone = gone_byte(m);
    const uint8_t face = psx_mod_read_byte(m + 0x46);
    for (uint32_t off = 8; off < W_MOBY; off += 4) {
        uint32_t w;
        memcpy(&w, body + off, 4);
        if (off != 0x34) psx_mod_write_word(m + off, w);
    }
    psx_mod_write_word(m + 0x18, 0);
    for (uint32_t off = 0; off < MG_MIND && k <= MG_CRYSTALS; ++off) psx_mod_write_byte(ai + off, magma.mind[k][off]);
    if (gone) {
        const uint32_t cell = ((uint32_t)rd(m + 12) >> 13) + (((uint32_t)rd(m + 16) >> 13) << 5);
        const uint32_t head = psx_mod_read_word(W_BUCKETS) + 4 * cell;
        psx_mod_write_word(m + 0x34, (psx_mod_read_word(m + 0x34) & 0xFFFF0000u) | cell);
        psx_mod_write_word(m + 4, psx_mod_read_word(head));
        psx_mod_write_word(head, m);
    } else {
        uint32_t pos[3];
        memcpy(pos, body + 12, sizeof pos);
        if (!k) psx_mod_write_byte(m + 0x46, face);
        moby_place(m, pos, psx_mod_read_word(m + 0x44));
    }
}

/* A new attempt: whatever is down here rises again. */
static void magma_revive(void) {
    for (int j = 0; j < MG_MONSTERS; ++j) {
        magma.struck[j] = 0;
        if (magma_down(j)) magma_rest(1 + MG_CRYSTALS + j);
    }
}

/* ---- what we tell the others ---- */

static void magma_talk_done(int k) {
    static const uint8_t npc[3] = {MG_HUNTER, MG_CHEDDA, MG_BIPPO};
    const int now = magma_byte(npc[k], 0x48) == (k ? 1 : 3);
    const uint8_t bit = (uint8_t)(1u << k);
    if (!now && (magma.talking & bit)) {
        magma.room.face[k] = magma_byte(npc[k], 0x46);
        ++magma.room.faces[k];
        magma.dirty = 1;
    }
    magma.talking = (uint8_t)(now ? magma.talking | bit : magma.talking & ~bit);
}

/* Results of our own scripts. Also runs while a dialogue is open: the orb is
 * won on the very tick its line starts. */
static void magma_sample(void) {
    MagmaRoom* r = &magma.room;
    const uint8_t facts = r->facts, leads = r->leads;
    const uint16_t dead = r->dead;
    r->facts |= psx_mod_read_byte(W_MAGMA_FLAGS) & (MG_WON_ROUND | MG_WON_FINAL | MG_WON_PARTY);
    /* 1 is the scene that ends with the lid closed, whatever happens to us. */
    if (magma_byte(MG_LID, 0x48) >= 1 && magma_byte(MG_LID, 0x48) <= 3) r->facts |= MG_CLOSED;
    r->leads = 0;
    /* The scene, Bippo's zap and the talisman are for whoever closed the lid. */
    if (magma_byte(MG_LID, 0x48) == 1) magma.closer = 1;
    if (magma_byte(MG_BIPPO, 0x49)) magma.closer = 0;
    if (magma.closer) r->leads |= MG_LEAD_LID;
    /* At the goal the round is over: Hunter ends it on his next update. */
    const uint32_t goal = psx_mod_read_byte(W_MAGMA_FINAL) ? 15 : 10;
    if (!magma.follow && psx_mod_read_word(W_MAGMA_ROUND) && psx_mod_read_word(W_MAGMA_SCORE) < goal &&
        psx_mod_read_word(W_MAGMA_RIVAL) < goal) r->leads |= MG_LEAD_ROUND;
    if (magma_party()) {
        r->leads |= MG_LEAD_PARTY;
        if (!((leads | r->resume) & MG_LEAD_PARTY) && magma_other(MG_LEAD_PARTY) < 0) {
            ++r->attempt;
            r->dead = 0;
            magma_revive();
        }
    }
    if ((r->leads & MG_LEAD_PARTY) || magma.helping)
        for (int j = 0; j < MG_MONSTERS; ++j) if (magma_down(j)) r->dead |= (uint16_t)(1u << j);
    /* A partner's kill arrives in `dead` before it falls here: this one is ours. */
    if (dead != 0xFFF && r->dead == 0xFFF) magma.shooter = 1;
    if (r->dead != 0xFFF || (r->facts & MG_WON_PARTY)) magma.shooter = 0;
    if (magma.shooter) r->leads |= MG_LAST_SHOT;
    r->final = magma.follow ? magma.final : psx_mod_read_byte(W_MAGMA_FINAL);
    r->score = (uint8_t)psx_mod_read_word(W_MAGMA_SCORE);
    r->rival = (uint8_t)psx_mod_read_word(W_MAGMA_RIVAL);
    if (facts != r->facts || leads != r->leads || dead != r->dead) magma.dirty = 1;
}

static void magma_send(void) {
    MagmaRoom* r = &magma.room;
    r->tag = 'V';
    r->level = W_MAGMA;
    for (int k = 0; k <= MG_CRYSTALS && (r->leads & MG_LEAD_ROUND); ++k) {
        const uint32_t m = magma_moby(magma_actor(k));
        MagmaPose* p = &r->pose[k];
        for (int c = 0; c < 3; ++c) p->pos[c] = rd(m + 12 + 4 * (uint32_t)c);
        for (uint32_t b = 0; b < 4; ++b) p->turn[b] = psx_mod_read_byte(m + 0x44 + b);
        for (uint32_t b = 0; b < 5; ++b) p->anim[b] = psx_mod_read_byte(m + 0x3C + b);
        p->glow = psx_mod_read_byte(m + 0x4C);
        p->state = psx_mod_read_byte(m + 0x48);
        p->zone = psx_mod_read_byte(m + 0x52);
        p->step = psx_mod_read_byte(m + 0x49);
    }
    if (spyro_mp_net_send_msg(r, sizeof *r)) magma.dirty = 0;
}

static void magma_idle_send(void) {
    if (!magma_active() || !magma.loaded || magma.base != g_base) return;
    magma_sample();
    for (int k = 0; k < 3; ++k) magma_talk_done(k);
    if (magma.dirty || g_frame % 15 == 0) magma_send();
}

/* The level is being loaded again. A round against Hunter passes to another
 * player among the crystals, or is over. Party Crashers goes on as it was if someone is still here. Alone, it starts again
 * from the checkpoint with every monster back, as in single player. */
static void magma_reload(void) {
    if (magma.reload) return;
    magma.reload = 1;
    MagmaRoom* r = &magma.room;
    r->resume = r->leads & MG_LEAD_PARTY;
    r->film = 0;
    if (r->leads & MG_LEAD_ROUND) ++r->drops;
    r->leads = 0;
    magma.shooter = 0;
    if (r->resume && !magma_company()) {
        ++r->attempt;
        r->dead = 0;
    }
    if (r->tag) spyro_mp_net_send_msg(r, sizeof *r);
}

static void magma_receive(const uint8_t* msg, int from) {
    MagmaRoom in, *r = &magma.room;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    r->facts |= in.facts & (MG_WON_ROUND | MG_WON_FINAL | MG_WON_PARTY | MG_CLOSED);
    const int8_t newer = (int8_t)(in.attempt - r->attempt);
    if (newer > 0) {
        r->attempt = in.attempt;
        r->dead = in.dead;
        if (magma.loaded && !magma.reload) magma_revive();
    } else if (!newer) r->dead |= in.dead;
    for (int k = 0; k < 3; ++k) if ((int8_t)(in.faces[k] - r->faces[k]) > 0) {
        r->faces[k] = in.faces[k];
        r->face[k] = in.face[k];
    }
    magma.peer[from] = in;
    magma.heard[from] = g_frame;
    magma.fresh[from] = 0xF;
}

/* ---- Hunter's round ---- */

static void magma_place(uint32_t m, const MagmaPose* p) {
    uint32_t to[3];
    int64_t far = 0;
    for (int c = 0; c < 3; ++c) {
        const int64_t d = (int64_t)p->pos[c] - rd(m + 12 + 4 * (uint32_t)c);
        far += d * d;
    }
    for (int c = 0; c < 3; ++c) {
        const int32_t at = rd(m + 12 + 4 * (uint32_t)c);
        to[c] = (uint32_t)(far > 1024LL * 1024 ? p->pos[c] : at + (p->pos[c] - at) / 2);
    }
    psx_mod_write_byte(m + 0x52, p->zone);
    moby_place(m, to, psx_mod_read_word(m + 0x44));
}

/* Smoke that rises from `at`, as at 0x8007F0F4 and 0x8007F200. */
static void magma_smoke(const uint32_t at[3], uint32_t rise) {
    if (!g_cpu) return;
    const uint32_t spawn = psx_mod_read_word(0x800670FCu);
    if (!in_ram(spawn)) return;
    const CPUState saved = *g_cpu;
    g_cpu->sp -= 0x40;
    const uint32_t arg = g_cpu->sp + 0x20;
    for (uint32_t c = 0; c < 3; ++c) {
        psx_mod_write_word(arg + 4 * c, at[c]);
        psx_mod_write_word(arg + 0x10 + 4 * c, c == 2 ? rise : 0);
    }
    g_cpu->a0 = 1;
    g_cpu->a1 = 0x23;
    g_cpu->a2 = arg;
    g_cpu->a3 = arg + 0x10;
    g_mp_api->call(g_cpu, spawn);
    *g_cpu = saved;
}

/* A sound of the crystal, higher with each step of its trail (0x8007F0C4). */
static void magma_rumble(uint32_t m, uint32_t id, uint32_t step) {
    if (!g_cpu) return;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = m;
    g_cpu->a1 = id;
    g_cpu->a2 = 0;
    g_mp_api->call(g_cpu, 0x80050648u);
    const uint32_t voice = g_cpu->v0;
    *g_cpu = saved;
    if (id == 1 && (int32_t)voice >= 0) call_native(0x80050C64u, voice, step * 0x80 + 0xF80, 0);
}

/* The trail of smoke that runs to where the leader's crystal comes out, and
 * the eruption. */
static void magma_trail(int j, uint32_t m, const MagmaPose* q) {
    uint32_t at[3];
    for (int c = 0; c < 3; ++c) at[c] = (uint32_t)q->pos[c];
    if (q->state == 2) {
        memcpy(magma.vent[j], at, sizeof at);
        if (magma.shown[j] == 2 && q->step != magma.step[j]) magma_rumble(m, 1, q->step);
        if (!(++magma.puff[j] & 3)) magma_smoke(at, 0x20);
    } else if (q->state == 3 && magma.shown[j] == 2) {
        magma_rumble(m, 2, 0);
        magma.puff[j] = 15;
    }
    if (q->state != 3) {
        if (q->state != 2) magma.puff[j] = 0;
    }
    else if (magma.puff[j]) {
        --magma.puff[j];
        magma_smoke(magma.vent[j], 0x40);
    }
    magma.shown[j] = q->state;
    magma.step[j] = q->step;
}

/* The same test as the native one at 0x8007F13C, on the leader's crystal. */
static void magma_catch(int j, uint32_t m) {
    double sum = 0;
    for (int c = 0; c < 3; ++c) {
        double d = (double)rd(W_SPYRO_ADDR + 4 * (uint32_t)c) - rd(m + 12 + 4 * (uint32_t)c);
        if (c < 2) d *= 0.75;
        sum += d * d;
    }
    if (sum >= 512.0 * 512.0 || (magma.reached[j] && g_frame - magma.reached[j] < 40)) return;
    magma.reached[j] = g_frame;
    ++magma.room.caught[j];
    magma.dirty = 1;
    call_native(0x80050648u, m, 0, 1); /* its sound, as at 0x8007F2C0 */
}

static void magma_round_stop(void) {
    magma.follow = 0;
    psx_mod_write_word(W_MAGMA_ROUND, 0);
    psx_mod_write_word(W_MAGMA_SCORE, 0);
    psx_mod_write_word(W_MAGMA_RIVAL, 0);
    psx_mod_write_byte(W_MAGMA_FINAL, magma.final);
    for (int k = 0; k <= MG_CRYSTALS; ++k) magma_rest(k);
    /* As loaded he speaks to whoever is near. We watched a round: we ask him. */
    const uint32_t h = psx_mod_read_word(magma_moby(MG_HUNTER));
    if (magma.kept && in_ram(h)) psx_mod_write_byte(h + 5, 0);
}

/* The leader says we caught the last crystal: our Hunter ends the round as if
 * it had been ours (0x8007E4EC), with the zap, the camera and the line. */
static void magma_crown(const MagmaRoom* p) {
    const uint32_t hunter = magma_moby(MG_HUNTER), h = psx_mod_read_word(hunter);
    magma_round_stop();
    if (!in_ram(h)) return;
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(h + 0x44 + 4 * c, psx_mod_read_word(hunter + 12 + 4 * c));
    psx_mod_write_word(h + 0x50, magma.body[0][0x46]);
    psx_mod_write_byte(W_MAGMA_FINAL, p->final);
    psx_mod_write_word(W_MAGMA_SCORE, p->final ? 15 : 10);
    psx_mod_write_word(W_MAGMA_RIVAL, p->rival < 9 ? p->rival : 9);
    psx_mod_write_word(W_MAGMA_ROUND, 1);
}

static void magma_crown_tick(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!magma_here(slot)) continue;
        const uint8_t crown = magma.peer[slot].crown;
        if (crown == magma.crowned[slot]) continue;
        /* One we only hear of when we arrive is not for us: we follow nobody. */
        if (magma.follow && (crown & 15) == spyro_mp_net_my_slot()) magma_crown(&magma.peer[slot]);
        magma.crowned[slot] = crown;
    }
    /* They left or died before the thanks: Hunter gives the orb to whoever talks. */
    if (magma.owed && ((magma.room.facts & magma.owed) || !magma_here(magma.owed_to) || g_frame - magma.owed_at > 600)) {
        magma.room.facts |= magma.owed;
        magma.owed = 0;
        magma.dirty = 1;
    }
}

/* A partner caught the last crystal of our round: the end of it is theirs. */
static void magma_abdicate(int slot) {
    MagmaRoom* r = &magma.room;
    const uint8_t final = psx_mod_read_byte(W_MAGMA_FINAL), bit = final ? MG_WON_FINAL : MG_WON_ROUND;
    r->crown = (uint8_t)((r->crown + 0x10) & 0xF0) | (uint8_t)slot;
    r->final = final;
    r->leads &= (uint8_t)~MG_LEAD_ROUND;
    if (!(psx_mod_read_byte(W_MAGMA_FLAGS) & bit)) {
        magma.owed = bit;
        magma.owed_to = slot;
        magma.owed_at = g_frame;
    }
    magma.final = final;
    magma_round_stop();
    magma.dirty = 1;
}

/* The player who led the round died or left. Whoever is still among the
 * crystals goes on with its score; the crystals start their cycle again. */
static void magma_round_adopt(void) {
    const MagmaRoom* p = &magma.peer[magma.leader];
    const uint32_t hunter = magma_moby(MG_HUNTER), h = psx_mod_read_word(hunter), goal = p->final ? 15 : 10;
    magma_round_stop();
    if (!in_ram(h) || gone_byte(hunter) || p->score >= goal || p->rival >= goal) return;
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(h + 0x44 + 4 * c, psx_mod_read_word(hunter + 12 + 4 * c));
    psx_mod_write_word(h + 0x50, magma.body[0][0x46]);
    psx_mod_write_word(h + 0x40, 0);
    for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(hunter + 0x44 + b, p->pose[0].turn[b]);
    psx_mod_write_byte(hunter + 0x52, p->pose[0].zone);
    uint32_t pos[3];
    memcpy(pos, p->pose[0].pos, sizeof pos);
    moby_place(hunter, pos, psx_mod_read_word(hunter + 0x44));
    psx_mod_write_byte(hunter + 0x4A, 0xFF);
    psx_mod_write_byte(hunter + 0x49, 0);
    /* Change of animation as at 0x8007EE4C. */
    psx_mod_write_byte(hunter + 0x40, 0x72);
    psx_mod_write_byte(hunter + 0x3D, 5);
    psx_mod_write_byte(hunter + 0x3F, 0);
    psx_mod_write_byte(hunter + 0x48, 5);
    psx_mod_write_byte(W_MAGMA_FINAL, p->final);
    psx_mod_write_word(W_MAGMA_SCORE, p->score);
    psx_mod_write_word(W_MAGMA_RIVAL, p->rival);
    psx_mod_write_word(W_MAGMA_ROUND, 1);
    magma.room.leads |= MG_LEAD_ROUND;
    magma.dirty = 1;
}

/* Returns 1 while the round we show has nobody but may still go on. */
static int magma_round_orphan(void) {
    const int me = spyro_mp_net_my_slot();
    if (magma_here(magma.leader) && magma.peer[magma.leader].drops == magma.drops) return 0; /* it just ended */
    if (!magma.widowed) magma.widowed = g_frame;
    const uint16_t others = magma.arena & (uint16_t)~(1u << me) & (uint16_t)~(1u << magma.leader);
    const unsigned age = g_frame - magma.widowed;
    if (magma.arena & (1u << me)) {
        if (!(others & ((1u << me) - 1)) || age > 60) {
            magma_round_adopt();
            magma.widowed = 0;
        }
        return 1;
    }
    return others && age < 120;
}

static void magma_round_tick(void) {
    const int me = spyro_mp_net_my_slot(), other = magma_other(MG_LEAD_ROUND);
    const int theirs = other >= 0 && !((magma.room.leads & MG_LEAD_ROUND) && me < other);
    if (!magma.kept) return;
    if (!theirs) {
        if (magma.follow && !magma_round_orphan()) magma_round_stop();
        return;
    }
    magma.widowed = 0;
    const MagmaRoom* p = &magma.peer[other];
    if (!magma.follow) {
        magma.follow = 1;
        magma.final = psx_mod_read_byte(W_MAGMA_FINAL);
        magma.room.leads &= (uint8_t)~MG_LEAD_ROUND;
        memset(magma.reached, 0, sizeof magma.reached);
        memset(magma.puff, 0, sizeof magma.puff);
        memset(magma.shown, 0, sizeof magma.shown);
    }
    magma.leader = other;
    magma.drops = p->drops;
    const uint32_t goal = p->final ? 15 : 10;
    /* The HUD shows it while this is set. At the goal, or when we go flying,
     * Hunter would end the round here too and take us along. */
    psx_mod_write_word(W_MAGMA_ROUND, psx_mod_read_word(W_SPYRO_ADDR + 0x58) != 0xE);
    psx_mod_write_byte(W_MAGMA_FINAL, p->final);
    psx_mod_write_word(W_MAGMA_SCORE, p->score < goal ? p->score : goal - 1);
    psx_mod_write_word(W_MAGMA_RIVAL, p->rival < goal ? p->rival : goal - 1);
    for (int k = 0; k <= MG_CRYSTALS; ++k) {
        const uint32_t m = magma_moby(magma_actor(k));
        const MagmaPose* q = &p->pose[k];
        if (!in_ram(psx_mod_read_word(m)) || gone_byte(m)) continue;
        psx_mod_write_byte(m + 0x48, MG_SHOWN);
        psx_mod_write_word(m + 0x18, 0);
        psx_mod_write_byte(m + 0x4A, 0xFF);
        psx_mod_write_byte(m + 0x4C, q->glow);
        if (magma.fresh[other] & (1u << k)) {
            magma.fresh[other] &= (uint8_t)~(1u << k);
            for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(m + 0x44 + b, q->turn[b]);
            for (uint32_t b = 0; b < 5; ++b) psx_mod_write_byte(m + 0x3C + b, q->anim[b]);
        }
        magma_place(m, q);
        if (k) magma_trail(k - 1, m, q);
        if (k && q->state == 3) magma_catch(k - 1, m);
    }
}

/* A partner reached a crystal of ours: it counts as if we had. */
static void magma_caught_tick(void) {
    uint32_t score = psx_mod_read_word(W_MAGMA_SCORE);
    for (int j = 0; j < MG_CRYSTALS; ++j) score += magma_byte(MG_CRYSTAL + j, 0x48) == 5; /* not counted yet */
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!magma_here(slot)) { magma.known[slot] = 0; continue; }
        for (int j = 0; j < MG_CRYSTALS; ++j) {
            const uint8_t n = magma.peer[slot].caught[j];
            const uint32_t m = magma_moby(MG_CRYSTAL + j);
            if (magma.known[slot] && n != magma.caught[slot][j] && (magma.room.leads & MG_LEAD_ROUND) &&
                psx_mod_read_byte(m + 0x48) == 3) {
                if (++score == (psx_mod_read_byte(W_MAGMA_FINAL) ? 15u : 10u)) magma_abdicate(slot);
                else psx_mod_write_byte(m + 0x48, 5);
            }
            magma.caught[slot][j] = n;
        }
        magma.known[slot] = 1;
    }
}

/* ---- Party Crashers ---- */

static void magma_party_stop(int won) {
    magma.helping = 0;
    psx_mod_write_byte(W_MAGMA_PARTY, 0);
    psx_mod_write_byte(magma_moby(MG_CHEDDA) + 0x49, 0);
    if (won) return;
    magma_revive();
    for (int j = 0; j < MG_MONSTERS; ++j) if (magma_byte(MG_MONSTER + j, 0x48)) magma_rest(1 + MG_CRYSTALS + j);
    psx_mod_write_word(W_MAGMA_ALIVE, 0);
}

/* The party becomes ours, as if we had accepted it: 2 is the stage in which
 * Chedda waits for the last monster, then zaps and thanks us. */
static void magma_party_adopt(void) {
    const uint32_t chedda = magma_moby(MG_CHEDDA), ai = psx_mod_read_word(chedda);
    if (!in_ram(ai)) return;
    magma.helping = 0;
    magma.orphan = 0;
    magma.held = 0;
    magma.room.resume |= MG_LEAD_PARTY; /* not a new attempt */
    psx_mod_write_byte(W_MAGMA_PARTY, 1);
    psx_mod_write_byte(ai + 2, 3);
    psx_mod_write_word(ai + 0x2C, 0);
    psx_mod_write_byte(chedda + 0x49, 2);
}

/* We lead the party and a partner shot the last monster: Chedda's zap and
 * thanks are for them. Let go, and they take over. If two last ones fell at
 * once nobody claims it, and after a moment it is ours again. */
static void magma_party_yield(uint32_t chedda) {
    if (magma.shooter || magma.room.dead != 0xFFF) {
        if (magma.held) psx_mod_write_byte(chedda + 0x49, 2);
        magma.held = 0;
        return;
    }
    /* 2: Chedda has not started the zap. A reload may bring any stage back. */
    if (!magma.held && magma.loaded && psx_mod_read_byte(chedda + 0x49) != 2) return;
    if (magma_shooter() >= 0) {
        magma.held = 0;
        magma.helping = 1;
        magma.orphan = 0;
        magma.room.leads &= (uint8_t)~MG_LEAD_PARTY;
        psx_mod_write_byte(chedda + 0x49, 3);
        magma.dirty = 1;
    } else if (magma.loaded && !magma.held) {
        magma.held = g_frame ? g_frame : 1;
        psx_mod_write_byte(chedda + 0x49, 3);
    } else if (magma.held && g_frame - magma.held > 45) {
        magma.held = 0;
        magma.shooter = 1;
        psx_mod_write_byte(chedda + 0x49, 2);
    }
}

static void magma_party_tick(void) {
    const uint32_t chedda = magma_moby(MG_CHEDDA);
    const int won = (psx_mod_read_byte(W_MAGMA_FLAGS) | magma.room.facts) & MG_WON_PARTY;
    if (!won && (magma.room.leads & MG_LEAD_PARTY)) magma_party_yield(chedda);
    const int mine = (magma.room.leads & MG_LEAD_PARTY) != 0;
    /* A leader who is reloading keeps the party, except from whoever ended it. */
    const int other = magma_other(MG_LEAD_PARTY);
    const int theirs = !won && other >= 0 && (!magma.shooter || (magma.peer[other].leads & MG_LEAD_PARTY));
    if (theirs && !mine && !magma.helping && psx_mod_read_byte(chedda + 0x48) != 1) {
        /* Our monsters rise too. 3 is a stage Chedda's script skips: the
         * invitation, the zap and the thanks are for whoever accepted. */
        magma.helping = 1;
        magma_revive();
        psx_mod_write_byte(W_MAGMA_PARTY, 1);
        psx_mod_write_byte(chedda + 0x49, 3);
    } else if (won && magma.helping) magma_party_stop(won);
    else if (!theirs && magma.helping) {
        /* Whoever led it left, or let go. Whoever shot the last monster takes
         * over, else the lowest slot; the rest wait for its claim. */
        int first = 1;
        for (int slot = 0; slot < spyro_mp_net_my_slot(); ++slot) if (magma_here(slot)) first = 0;
        const int shooter = magma_shooter();
        if (magma.shooter) first = shooter < 0 || spyro_mp_net_my_slot() < shooter;
        else if (shooter >= 0) first = 0;
        if (!magma.orphan) magma.orphan = g_frame;
        if (psx_mod_read_byte(chedda + 0x48) != 1 && (first || g_frame - magma.orphan > 90)) magma_party_adopt();
    } else {
        magma.orphan = 0;
        /* We led it and died. The checkpoint of a player who took over is older than the party. */
        if (!won && !magma.helping && !theirs && (magma.room.resume & MG_LEAD_PARTY) &&
            (!psx_mod_read_byte(W_MAGMA_PARTY) || (!psx_mod_read_byte(chedda + 0x49) && magma.room.dead != 0xFFF)))
            magma_party_adopt();
    }
    if (won || !(mine || magma.helping)) return;
    uint32_t alive = 0, asleep = 0;
    for (int j = 0; j < MG_MONSTERS; ++j) {
        if (magma_down(j)) continue;
        const uint32_t m = magma_moby(MG_MONSTER + j);
        if (magma.room.dead & (1u << j)) {
            /* The native hit plays its fall and takes it off the count. A
             * distant one never reads it, and one still under the lava was
             * shot before we got here. */
            if (!magma.struck[j]) magma.struck[j] = g_frame;
            if (!psx_mod_read_byte(m + 0x48) || g_frame - magma.struck[j] > 120) {
                moby_hide(MG_MONSTER + j);
                continue;
            }
            psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000000u);
        }
        /* One that has not risen yet adds itself to the count when it does. */
        if (psx_mod_read_byte(m + 0x48)) ++alive;
        else asleep = 1;
    }
    psx_mod_write_word(W_MAGMA_ALIVE, alive ? alive : asleep);
}

/* ---- results ---- */

/* Bippo would wait for the lid, reload us beside them and speak. Instead they
 * turn around as at 0x8007BD54 and wait for us to come and talk. */
static void magma_bippo_waits(void) {
    const uint32_t bippo = magma_moby(MG_BIPPO), mind = psx_mod_read_word(bippo);
    if (!in_ram(mind) || psx_mod_read_byte(bippo + 0x49)) return;
    uint32_t pos[3];
    for (uint32_t c = 0; c < 3; ++c) pos[c] = psx_mod_read_word(bippo + 12 + 4 * c);
    psx_mod_write_word(mind + 0x2C, 0);
    psx_mod_write_byte(mind + 5, 0);
    psx_mod_write_byte(bippo + 0x49, 1);
    psx_mod_write_byte(bippo + 0x46, (uint8_t)(psx_mod_read_byte(bippo + 0x46) + 0x80));
    moby_place(bippo, pos, psx_mod_read_word(bippo + 0x44));
}

/* Start the lid's animation as at 0x8007FBA8, or leave it closed as at 0x8007FD14. */
static void magma_lid_tick(void) {
    const uint32_t lid = magma_moby(MG_LID), ai = psx_mod_read_word(lid);
    if (!(magma.room.facts & MG_CLOSED) || !in_ram(ai)) return;
    const uint8_t state = psx_mod_read_byte(lid + 0x48);
    /* Two players can land on it together: the lower slot keeps the scene. */
    const int other = magma.closer ? magma_other(MG_LEAD_LID) : -1;
    const int yield = other >= 0 && other < spyro_mp_net_my_slot();
    if (!state || (yield && state == 1)) {
        const uint32_t vent = psx_mod_read_word(ai + 0x30);
        if (vent < (uint32_t)g_count && moby_type(magma_moby((int)vent)) == 0x400)
            psx_mod_write_byte(magma_moby((int)vent) + 0x48, 1);
        if (magma.loaded) {
            const uint8_t start[10] = {'A', (uint8_t)psx_mod_read_word(ai + 0x2C), 0, 0, 0, 0, 0, 0, 0xFC, 0};
            run_anim(start);
        }
        psx_mod_write_byte(lid + 0x48, magma.loaded ? 2 : 3);
    }
    if (yield) {
        magma.closer = 0;
        magma.room.leads &= (uint8_t)~MG_LEAD_LID;
        const uint32_t list = psx_mod_read_word(0x80066F2Cu);
        if (in_ram(list)) call_native(0x8001F4A4u, psx_mod_read_word(list + 0x14), 0, 0);
        psx_mod_write_word(W_SPYRO_ADDR + 0x20C, 0);
    }
    if (!magma.closer) magma_bippo_waits();
}

/* An orb someone else won. Their NPC has moved on to the next line, so ours
 * does too once we have the orb. If its winner left before the line that hands
 * it over, 0x8003A0D8 still gives it to whoever talks. */
static void magma_orbs_tick(void) {
    const uint8_t won = magma.room.facts & (MG_WON_ROUND | MG_WON_FINAL | MG_WON_PARTY);
    const uint8_t flags = psx_mod_read_byte(W_MAGMA_FLAGS), given = psx_mod_read_byte(W_MAGMA_GIVEN);
    if (won & ~flags) psx_mod_write_byte(W_MAGMA_FLAGS, flags | won);
    const uint8_t next = won & psx_mod_read_byte(W_MAGMA_ORBS) & ~given;
    const uint32_t hunter = magma_moby(MG_HUNTER), chedda = magma_moby(MG_CHEDDA);
    const uint32_t h = psx_mod_read_word(hunter), c = psx_mod_read_word(chedda);
    uint8_t done = 0;
    if ((next & MG_WON_PARTY) && in_ram(c) && !psx_mod_read_byte(chedda + 0x48) && !psx_mod_read_byte(chedda + 0x49) &&
        psx_mod_read_byte(c + 5) != 2) { /* 2: about to thank us too */
        psx_mod_write_byte(c + 2, 1);
        psx_mod_write_byte(c + 5, 0xFF);
        done |= MG_WON_PARTY;
    }
    if ((next & (MG_WON_ROUND | MG_WON_FINAL)) && in_ram(h) && psx_mod_read_byte(hunter + 0x48) < 3 &&
        !psx_mod_read_byte(hunter + 0x49)) {
        const int all = (won & MG_WON_FINAL) != 0;
        psx_mod_write_byte(W_MAGMA_FINAL, 1);
        psx_mod_write_byte(h + 2, all ? 7 : 8); /* 8 invites us to the round to 15 */
        psx_mod_write_byte(h + 5, all ? 0xFF : 0);
        done |= next & (MG_WON_ROUND | MG_WON_FINAL);
    }
    if (done) psx_mod_write_byte(W_MAGMA_GIVEN, given | done);
}

static void magma_face_tick(void) {
    static const uint8_t npc[3] = {MG_HUNTER, MG_CHEDDA, MG_BIPPO};
    static uint8_t seen[3];
    for (int k = 0; k < 3; ++k) {
        const uint32_t m = magma_moby(npc[k]);
        magma_talk_done(k);
        if (!magma.loaded) seen[k] = 0;
        if (!magma.room.faces[k] || seen[k] == magma.room.faces[k] || (magma.talking & (1u << k)) ||
            (!k && (psx_mod_read_word(W_MAGMA_ROUND) || psx_mod_read_byte(m + 0x48) > 2))) continue;
        seen[k] = magma.room.faces[k];
        if (psx_mod_read_byte(m + 0x46) == magma.room.face[k]) continue;
        uint32_t pos[3];
        for (uint32_t c = 0; c < 3; ++c) pos[c] = psx_mod_read_word(m + 12 + 4 * c);
        psx_mod_write_byte(m + 0x46, magma.room.face[k]);
        moby_place(m, pos, psx_mod_read_word(m + 0x44));
    }
}

/* ---- the fauns' scenes ---- */

/* 0x8001F4A4 films and locks us when an Earthshaper is shoved into reach of a
 * faun. The scene is for whoever shoved it; the others see the actors play it.
 * Returns 1 to skip the call. */
static int magma_camera(const CPUState* cpu) {
    if (g_level != W_MAGMA || !magma_active()) return 0;
    const uint32_t ra = cpu->ra;
    const int start = ra == 0x8007C2D4u || ra == 0x8007C52Cu || ra == 0x8007C620u;
    if (!start && ra != 0x8007C944u && ra != 0x8007CAF8u) return 0;
    const uint32_t k = (cpu->s4 - magma_moby(MG_FAUN)) / W_MOBY;
    if (k >= MG_FAUNS || cpu->s4 != magma_moby(MG_FAUN + (int)k)) return 0;
    const uint8_t bit = (uint8_t)(1u << k);
    if (!start) {
        const int ours = (magma.room.film & bit) != 0;
        magma.room.film &= (uint8_t)~bit;
        return !ours;
    }
    if (magma.room.film & bit) return 0;
    int64_t mine = -1, best = -1;
    const uint32_t shaper = g_base + cpu->s0;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (magma_here(slot) && (magma.peer[slot].film & bit)) return 1;
    SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    for (int i = -1; i < n; ++i) {
        int64_t sum = 0;
        if (i >= 0 && (peers[i].cur.level != W_MAGMA || peers[i].cur.game_state)) continue;
        for (uint32_t c = 0; c < 3; ++c) {
            int32_t at = rd(W_SPYRO_ADDR + 4 * c);
            if (i >= 0) memcpy(&at, peers[i].cur.block + 4 * c, 4);
            const int64_t d = (int64_t)at - rd(shaper + 12 + 4 * c);
            sum += d * d;
        }
        if (i < 0) mine = sum;
        else if (best < 0 || sum < best) best = sum;
    }
    if (best >= 0 && best < mine) return 1;
    magma.room.film |= bit;
    magma.filming[k] = g_frame;
    magma.dirty = 1;
    return 0;
}

/* A partner closer to the faun can finish the scene for us: let go of our camera. */
static void magma_film_tick(void) {
    for (int k = 0; k < MG_FAUNS; ++k) {
        if (!(magma.room.film & (1u << k))) continue;
        const uint32_t m = magma_moby(MG_FAUN + k), ai = psx_mod_read_word(m);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        const int on = in_ram(ai) && !gone_byte(m) && ((state == 5 && psx_mod_read_word(ai + 0x2C)) || state == 4 || state == 6 ||
                       (state >= 9 && state <= 11) || (state == 12 && psx_mod_read_word(ai + 0x2C)));
        const unsigned age = g_frame - magma.filming[k];
        if ((on || age < 60) && age < 1200) continue;
        magma.room.film &= (uint8_t)~(1u << k);
        const uint32_t list = psx_mod_read_word(0x80066F2Cu);
        if (in_ram(ai) && in_ram(list) && psx_mod_read_byte(ai))
            call_native(0x8001F4A4u, psx_mod_read_word(list + 4u * psx_mod_read_byte(ai) - 4u), 0, 0);
    }
}

/* A faun freezes an Earthshaper (+0x49 = 1) and has it killed a moment later. */
static void magma_shapers_tick(void) {
    for (int k = 0; k < MG_FAUNS; ++k) {
        /* The network can take the faun past the tick on which it throws. */
        const uint32_t m = magma_moby(MG_FAUN + k), ai = psx_mod_read_word(m);
        if (gone_byte(m) || psx_mod_read_byte(m + 0x48) != 12 || !in_ram(ai)) continue;
        const uint32_t rock = psx_mod_read_word(ai + 0x20);
        if (in_ram(rock) && moby_type(rock) == MG_ROCK && psx_mod_read_word(rock) && !gone_byte(rock) &&
            !psx_mod_read_byte(rock + 0x48)) psx_mod_write_byte(rock + 0x48, 1);
    }
    for (int k = 0; k < MG_SHAPERS; ++k) {
        const uint32_t m = magma_moby(MG_SHAPER + k);
        if (gone_byte(m) || psx_mod_read_byte(m + 0x49) != 1) {
            magma.frozen[k] = 0;
        } else if (!magma.frozen[k]) {
            magma.frozen[k] = g_frame ? g_frame : 1;
        } else if (g_frame - magma.frozen[k] > 900) {
            psx_mod_write_byte(m + 0x48, 0x63);         /* nobody finished it: it would stand there for ever */
        }
    }
}

/* We left the room: what we showed of the others goes back to normal. */
static void magma_leave(void) {
    if (magma.loaded && !magma.reload && g_cpu && magma.base == psx_mod_read_word(W_MOBYS_PTR) &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_MAGMA && psx_mod_read_word(W_LEVEL_TICK) >= magma.tick) {
        const uint32_t base = g_base;
        g_base = magma.base;
        if (magma.follow) magma_round_stop();
        if (magma.helping) magma_party_stop((psx_mod_read_byte(W_MAGMA_FLAGS) & MG_WON_PARTY) != 0);
        g_base = base;
    }
    memset(&magma, 0, sizeof magma);
}

static void magma_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    const unsigned mine = 1u << me->slot;
    magma.present = mine;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_MAGMA) magma.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(magma.present & (1u << slot))) magma.heard[slot] = 0;
    /* Hunter's crystals come out within 13000 of here. */
    magma.arena = 0;
    for (int i = -1; i < n; ++i) {
        int32_t at[3];
        if (i >= 0 && (peers[i].cur.level != W_MAGMA || peers[i].cur.game_state == 3)) continue;
        if (i < 0 && psx_mod_read_word(W_STATE_ADDR) == 3) continue;
        for (uint32_t c = 0; c < 3; ++c) {
            at[c] = rd(W_SPYRO_ADDR + 4 * c);
            if (i >= 0) memcpy(&at[c], peers[i].cur.block + 4 * c, 4);
        }
        const int64_t dx = at[0] - 71000, dy = at[1] - 108000;
        if (dx * dx + dy * dy < 17000LL * 17000 && at[2] > 12000 && at[2] < 24000)
            magma.arena |= (uint16_t)(1u << (i < 0 ? me->slot : peers[i].slot));
    }
    if (magma.present != mine) magma.shared = 1;
    if (magma.reload || magma.base != g_base || tick < magma.tick) {
        /* A new load of the actors. What the room did stays for the visit.
         * A player who was always alone gets the native checkpoint. */
        if (magma.helping) psx_mod_write_byte(W_MAGMA_PARTY, 0);
        if (magma.follow) {
            psx_mod_write_word(W_MAGMA_ROUND, 0);
            psx_mod_write_byte(W_MAGMA_FINAL, magma.final);
        }
        magma.reload = magma.loaded = magma.kept = magma.follow = magma.helping = magma.closer = 0;
        magma.talking = magma.shooter = 0;
        magma.held = 0;
        memset(magma.struck, 0, sizeof magma.struck);
        magma.base = g_base;
        magma.room.leads = magma.room.film = 0;
        if (!magma.shared) memset(&magma.room, 0, sizeof magma.room);
    }
    magma.tick = tick;
    if (tick < 5) return;
    if (!magma.loaded) magma_keep();
    magma_sample();
    magma_crown_tick();
    magma_round_tick();
    magma_caught_tick();
    if (!magma.loaded) magma_party_tick(); /* reads resume */
    if (tick > 60 || (magma.room.leads & MG_LEAD_PARTY)) magma.room.resume = 0;
    if (magma.loaded) magma_party_tick();
    magma_lid_tick();
    magma_orbs_tick();
    magma_face_tick();
    magma_film_tick();
    magma_shapers_tick();
    magma.loaded = 1;
    if (n && (magma.dirty || g_frame % (magma.room.leads & MG_LEAD_ROUND ? 2 : 20) == 0)) magma_send();
}

static int magma_local_anim(uint32_t id) { return id == 1; }   /* The volcano's lid */

static int magma_on_camera(CPUState* cpu) { return magma_camera(cpu); }

static int magma_awarded(void) { return psx_mod_read_byte(W_MAGMA_ORBS) || psx_mod_read_byte(W_MAGMA_TALISMAN); }

static void magma_reset(void) { memset(&magma, 0, sizeof magma); }

static void magma_on_leave(unsigned why) {
    (void)why;
    magma_leave();
}

static void magma_paused(uint32_t state) {
    if (state == 1 || state == 4) magma_idle_send();
}

static int magma_on_receive(const Packet* p) {
    if (!room_packet(p, W_MAGMA, sizeof(MagmaRoom))) return 0;
    if (magma_active()) magma_receive(p->msg, p->from);
    return 1;
}

static void magma_on_tick(const Tick* t) {
    if (magma_active()) magma_tick(t->me, t->peers, t->n_peers);
}

const LevelModule magma_level = {
    .id = W_MAGMA,
    .reset = magma_reset,
    .leave = magma_on_leave,
    .paused = magma_paused,
    .receive = magma_on_receive,
    .tick = magma_on_tick,
    .awarded = magma_awarded,
    .reload = magma_reload,
    .local_actor = magma_local,
    .local_anim = magma_local_anim,
    .on_camera = magma_on_camera,
};
