/* Ripto's Arena. One client leads the fight, as in levels/gulp.c: its Ripto,
 * Gulp, bird and orbs are the real ones and it streams them. The lead follows the
 * player nearest to Ripto, goes to whoever lands a hit, and passes on when its
 * holder dies, watches a scene or leaves.
 * The fight has three parts (on foot, on Gulp, in the air) with a scene between
 * them. Each client plays the scenes and sets up the next part by itself, since
 * they move its own Spyro and camera. A client further into the fight never
 * follows one that is behind, so nobody who loads the level can restart it.
 * Orbs live in different slots on each client, so they have an id. Whoever picks
 * one up tells the others. Spyro's power is kept inside Ripto's AI: it stays local. */
#include "levels.h"
#include "../actors/actors.h"

#define W_FIREBALL_TYPE 0x2C2u     /* what Spyro spits with a power of the last fight */
#define W_FIREBALL_LEN  40

#define RI_SPAWN 0x800881B0u
#define RI_SPYRO_ORBS 0x80067084u
#define RI_RIPTO_ORBS 0x80067088u
#define RI_ORB 0x2B9u
#define RI_BOMB 0x2EAu             /* what Gulp carries on his back */
#define RI_HELPER 0x262u           /* the lights around Ripto before a shot */
#define RI_NONE 0xFFu
#define RI_TAKEN_BY_RIPTO 0xFEu
#define RI_HIT 0x140000u           /* moby +0x18: what costs Ripto life on foot and on Gulp */
enum { RI_GULP, RI_BIRD, RI_RIPTO, RI_DROPPER, RI_BODIES };
enum { RI_ORBS = 12, RI_LISTED = 6, RI_BODY = 0x50, RI_MIND = 0x9C, RI_GULP_MIND = 0xA8, RI_BIRD_MIND = 0x44,
       RI_DROPPER_MIND = 0x18, RI_ORB_MIND = 0x18, RI_LOOK = 20,
       RI_MINDS = RI_GULP_MIND + RI_BIRD_MIND + RI_MIND + RI_DROPPER_MIND };
enum { RI_ROOM, RI_TAKE, RI_WON };
enum { RI_LEAVING = 0x62, RI_SCENE = 0x63, RI_ENTERING = 0x64 };   /* states of Ripto between two parts */
static const uint8_t ripto_mind_len[RI_BODIES] = {RI_GULP_MIND, RI_BIRD_MIND, RI_MIND, RI_DROPPER_MIND};
static const uint16_t ripto_mind_at[RI_BODIES] = {0, RI_GULP_MIND, RI_GULP_MIND + RI_BIRD_MIND, RI_GULP_MIND + RI_BIRD_MIND + RI_MIND};

typedef struct {
    uint16_t id, pad;
    int32_t pos[3];
    uint8_t look[RI_LOOK], mind[RI_ORB_MIND];        /* look: +0x3C..+0x4F */
} RiptoOrbMsg;

typedef struct {
    uint8_t tag, level, kind, heir;    /* heir: slot that should take the lead, or RI_NONE */
    uint16_t term, target;             /* target: id of the orb Gulp is after, 0 = none */
    uint16_t ripto_orbs, path[4];      /* path: the bird's cursors, which live outside its AI */
    uint8_t body[RI_BODIES][RI_BODY], mind[RI_MINDS];      /* mind: one after another */
    uint8_t n, pad[3];
    RiptoOrbMsg orb[RI_LISTED];
} RiptoRoom;
_Static_assert(sizeof(RiptoRoom) <= SPYRO_MP_MSG_MAX, "the room has to fit in a message");

typedef struct {
    uint8_t tag, level, kind, pad;
    uint16_t id;
} RiptoTake;

typedef struct {
    uint16_t id;                       /* 0 = free entry */
    uint8_t owner, told;               /* who took it, RI_NONE while it is there; times we told it */
    uint32_t m;
    int32_t pos[3];
    unsigned seen, gone;               /* listed by the leader; gone here */
} RiptoOrb;

static struct {
    uint32_t base, tick;
    uint8_t loaded, reload, lead, fresh, known, creating;
    uint8_t was[3];                    /* states of the three bodies after the last tick */
    int leader;
    uint16_t term, count;
    unsigned since, heard;
    int hp, spyro_orbs, ripto_orbs;
    unsigned won_until, win;
    RiptoRoom room;
    RiptoOrb orb[RI_ORBS];
} ripto;

int ripto_active(void) {
    return g_base && g_level == W_RIPTO && g_count > 3 && moby_type(g_base + RI_RIPTO * W_MOBY) == 0x2AF &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_RIPTO && spyro_mp_net_my_slot() >= 0;
}

/* The others are Elora, the scene director and scenery: personal. */
static int ripto_local(int i, uint32_t type) {
    (void)i;
    (void)type;
    return 1;
}

static uint32_t ripto_moby(int b) { return g_base + (uint32_t)b * W_MOBY; }

/* 0 on foot, 1 on Gulp, 2 in the air, 3 beaten. */
static int ripto_part(uint8_t phase) { return phase < 3 ? 0 : phase - 2; }

static int ripto_between(uint8_t state) { return state >= RI_LEAVING && state <= RI_ENTERING; }

/* Fields of each AI that only make sense on their own client: pointers, handles
 * of sounds, the trails' ring, the actors spawned there and Spyro's own power. */
static int ripto_private(int b, uint32_t off) {
    switch (b) {
    case RI_RIPTO:
        return off < 4 || (off >= 0x18 && off < 0x3C) || (off >= 0x44 && off < 0x50) || (off >= 0x5C && off < 0x60) ||
               off == 0x62 || off == 0x63 || (off >= 0x6A && off < 0x70) || (off >= 0x80 && off < 0x84) ||
               (off >= 0x8C && off < 0x90);
    case RI_GULP:
        return (off >= 0x34 && off < 0x38) || (off >= 0x4C && off < 0x58) || (off >= 0x64 && off < 0x68) ||
               (off >= 0x88 && off < 0x8C) || off >= 0xA0;
    case RI_BIRD:
        return off < 8 || (off >= 0x34 && off < 0x3C) || off >= 0x40;
    default:
        return off < 0x14;
    }
}

static void ripto_call(uint32_t fn, uint32_t a0, uint32_t a1) {
    if (!g_cpu) return;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = a0;
    g_cpu->a1 = a1;
    g_mp_api->call(g_cpu, fn);
    *g_cpu = saved;
}

/* Stops the looping sound of actor m whose handle is at `at`, as at 0x8007FFA0. */
static void ripto_hush(uint32_t m, uint32_t at) {
    const uint32_t voice = psx_mod_read_word(at);
    if (!g_cpu || (int32_t)voice < 0) return;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = m;
    g_cpu->a1 = voice;
    g_mp_api->call(g_cpu, 0x80050B74u);
    const uint32_t on = g_cpu->v0;
    *g_cpu = saved;
    if (on) ripto_call(0x80050A40u, voice, 0);
    psx_mod_write_word(at, 0xFFFFFFFFu);
}

static int ripto_live(uint32_t m, uint32_t type) {
    return in_ram(m) && m >= g_base && !((m - g_base) % W_MOBY) && !gone_byte(m) && moby_type(m) == type;
}

/* A state that skipped its native end leaves its lights, bombs and sounds behind. */
static void ripto_drop_lights(uint32_t ai) {
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t m = psx_mod_read_word(ai + 0x2C + 4 * k);
        psx_mod_write_word(ai + 0x2C + 4 * k, 0);
        if (ripto_live(m, RI_HELPER)) despawn_spawned(m);
    }
}

static void ripto_drop_bombs(uint32_t ai) {
    for (uint32_t k = 0; k < 2; ++k) {
        const uint32_t m = psx_mod_read_word(ai + 0x4C + 4 * k), glow = psx_mod_read_word(ai + 0xA0 + 4 * k);
        psx_mod_write_word(ai + 0x4C + 4 * k, 0);
        if (ripto_live(m, RI_BOMB)) psx_mod_write_byte(m + 0x48, 1);
        if (glow) ripto_call(0x80050640u, glow, 0);
        psx_mod_write_word(ai + 0xA0 + 4 * k, 0);
    }
}

/* ---- orbs ---- */

static RiptoOrb* ripto_find(uint16_t id) {
    for (int k = 0; k < RI_ORBS && id; ++k) if (ripto.orb[k].id == id) return &ripto.orb[k];
    return NULL;
}

static int ripto_there(const RiptoOrb* o) { return o->id && !o->gone && ripto_live(o->m, RI_ORB); }

static RiptoOrb* ripto_track(uint16_t id, uint32_t m) {
    RiptoOrb* o = NULL;
    for (int k = 0; k < RI_ORBS; ++k) {
        RiptoOrb* c = &ripto.orb[k];
        if (!c->id) { o = c; break; }
        if (c->gone && (!o || c->gone < o->gone)) o = c;
    }
    if (!o) return NULL;
    memset(o, 0, sizeof *o);
    o->id = id;
    o->m = m;
    o->owner = RI_NONE;
    o->seen = g_frame;
    for (int c = 0; m && c < 3; ++c) o->pos[c] = rd(m + 12 + 4 * (uint32_t)c);
    return o;
}

/* The level's spawn function. Only the leader's orbs are real. The native code
 * copes with a full array, which is what the others see. */
static void ripto_spawn(CPUState* cpu) {
    const uint32_t type = cpu->a0, parent = cpu->a1;
    if (!ripto_active()) { g_mp_api->base(cpu); return; }
    if (parent == ripto_moby(RI_RIPTO) || parent == ripto_moby(RI_GULP)) { shots_spawn(cpu); return; }
    const int orb = type == RI_ORB && !ripto.creating && ripto.loaded && parent == ripto_moby(RI_DROPPER);
    if (orb && !ripto.lead) { cpu->v0 = 0; return; }
    g_mp_api->base(cpu);
    const uint32_t m = cpu->v0;
    if (!orb || !in_ram(m)) return;
    ripto.count = (uint16_t)((ripto.count + 1) & 0xFFF);
    if (!ripto.count) ripto.count = 1;
    ripto_track((uint16_t)(spyro_mp_net_my_slot() << 12 | ripto.count), m);
}

static uint32_t ripto_create(void) {
    const uint32_t slot = psx_mod_read_word(W_SPAWN_NEXT), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!g_cpu || !in_ram(slot) || !in_ram(limit) || slot < psx_mod_read_word(W_ARRAY_END) ||
        slot >= limit - 4 * W_MOBY || psx_mod_read_word(W_SPAWN_FN_PTR) != RI_SPAWN) return 0;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = RI_ORB;
    g_cpu->a1 = ripto_moby(RI_DROPPER);
    ripto.creating = 1;
    g_mp_api->call(g_cpu, RI_SPAWN);
    ripto.creating = 0;
    const uint32_t m = g_cpu->v0;
    *g_cpu = saved;
    return in_ram(m) && in_ram(psx_mod_read_word(m)) ? m : 0;
}

static void ripto_remove(RiptoOrb* o) {
    if (ripto_there(o)) {
        const uint32_t gulp_ai = psx_mod_read_word(ripto_moby(RI_GULP));
        if (in_ram(gulp_ai) && psx_mod_read_word(gulp_ai + 0x88) == o->m) psx_mod_write_word(gulp_ai + 0x88, 0);
        despawn_spawned(o->m);
    }
    o->gone = g_frame;
}

static void ripto_lose(uint32_t counter, uint32_t spent) {
    const int n = rd(counter);
    if (n > 0 && !psx_mod_read_word(spent)) psx_mod_write_word(counter, (uint32_t)(n - 1));
}

/* Two players can take the same orb inside the network delay. The lower slot
 * keeps it. Any player keeps it over Ripto. */
static void ripto_taken(uint16_t id, int from) {
    const uint32_t ai = psx_mod_read_word(ripto_moby(RI_RIPTO));
    RiptoOrb* o = ripto_find(id);
    if (!o && !(o = ripto_track(id, 0))) return;
    if (o->owner == spyro_mp_net_my_slot()) {
        if (from > spyro_mp_net_my_slot()) return;
        ripto_lose(RI_SPYRO_ORBS, ai + 0x8C);
        ripto.spyro_orbs = rd(RI_SPYRO_ORBS);
    } else if (o->owner == RI_TAKEN_BY_RIPTO && ripto.lead) {
        ripto_lose(RI_RIPTO_ORBS, ai + 0x88);
        ripto.ripto_orbs = rd(RI_RIPTO_ORBS);
    }
    o->owner = (uint8_t)from;
    o->told = 0;
    if (!o->gone) ripto_remove(o);
}

/* What happened to the orbs since the last tick. */
static void ripto_watch_orbs(const Player* me) {
    int mine = rd(RI_SPYRO_ORBS) - ripto.spyro_orbs, his = rd(RI_RIPTO_ORBS) - ripto.ripto_orbs;
    for (int k = 0; k < RI_ORBS; ++k) {
        RiptoOrb* o = &ripto.orb[k];
        if (!o->id) continue;
        if (!o->gone && !ripto_there(o)) {
            const int64_t d = dist2(me, o->pos[0], o->pos[1], o->pos[2]);
            o->gone = g_frame ? g_frame : 1;
            if (mine > 0 && d < 3000LL * 3000) {
                --mine;
                o->owner = (uint8_t)me->slot;
                o->told = 5;
            } else if (his > 0 && ripto.lead) {
                --his;
                o->owner = RI_TAKEN_BY_RIPTO;
            }
        }
        if (o->gone) {
            if (o->told && (g_frame - o->gone) % 6 == 0) {
                const RiptoTake t = {'V', W_RIPTO, RI_TAKE, 0, o->id};
                --o->told;
                spyro_mp_net_send_msg(&t, sizeof t);
            }
            if (g_frame - o->gone > 180 && g_frame - o->seen > 120) memset(o, 0, sizeof *o);
            continue;
        }
        for (int c = 0; c < 3; ++c) o->pos[c] = rd(o->m + 12 + 4 * (uint32_t)c);
        if (!ripto.lead) psx_mod_write_byte(o->m + 0x49, 0);       /* our Ripto must not take it */
    }
}

static void ripto_apply_orbs(const RiptoRoom* r) {
    for (int k = 0; k < RI_ORBS; ++k) {
        RiptoOrb* o = &ripto.orb[k];
        if (!o->id) continue;
        for (int j = 0; j < r->n; ++j) if (r->orb[j].id == o->id) o->seen = g_frame;
        if (!o->gone && g_frame - o->seen > 20) ripto_remove(o);
    }
    for (int j = 0; j < r->n; ++j) {
        const RiptoOrbMsg* in = &r->orb[j];
        RiptoOrb* o = ripto_find(in->id);
        const uint8_t state = in->look[0x48 - 0x3C];
        uint32_t turn;
        if (state >= 0x80 || (o && o->owner != RI_NONE)) continue;
        const int fresh = !o || o->gone;
        if (fresh) {
            if (o) memset(o, 0, sizeof *o);
            const uint32_t m = ripto_create();
            if (!m) continue;
            if (!(o = ripto_track(in->id, m))) { despawn_spawned(m); continue; }
        }
        int64_t far = 0;
        for (int c = 0; c < 3; ++c) {
            const int64_t d = (int64_t)in->pos[c] - rd(o->m + 12 + 4 * (uint32_t)c);
            far += d * d;
        }
        /* It falls and bounces the same way on every client. Only a real gap needs help. */
        if (!fresh && far < 500LL * 500) continue;
        const uint32_t ai = psx_mod_read_word(o->m);
        for (uint32_t off = 0; off < RI_LOOK; ++off) psx_mod_write_byte(o->m + 0x3C + off, in->look[off]);
        memcpy(&turn, in->look + 8, 4);
        moby_place(o->m, (const uint32_t*)in->pos, turn);
        for (uint32_t off = 0; off < RI_ORB_MIND; ++off)
            if (off < 0x10 || off >= 0x14) psx_mod_write_byte(ai + off, in->mind[off]);   /* +0x10: Ripto */
        psx_mod_write_byte(o->m + 0x49, 0);
        memcpy(o->pos, in->pos, sizeof o->pos);
    }
}

/* ---- snapshots ---- */

/* The two routes of the bird hold the next point (+2) and the direction (+0xA). */
static uint32_t ripto_path(int k) {
    const uint32_t ai = psx_mod_read_word(ripto_moby(RI_BIRD));
    const uint32_t p = in_ram(ai) ? psx_mod_read_word(ai + (k < 2 ? 4 : 0x38)) : 0;
    return in_ram(p) && in_ram(p + 12) ? p + (k & 1 ? 0xA : 2) : 0;
}

static void ripto_send_room(uint8_t heir) {
    RiptoRoom r;
    memset(&r, 0, sizeof r);
    r.tag = 'V';
    r.level = W_RIPTO;
    r.kind = RI_ROOM;
    r.heir = heir;
    r.term = ripto.term;
    r.ripto_orbs = (uint16_t)rd(RI_RIPTO_ORBS);
    for (int k = 0; k < 4; ++k) if (ripto_path(k)) r.path[k] = rd16(ripto_path(k));
    for (int b = 0; b < RI_BODIES; ++b) {
        const uint32_t m = ripto_moby(b), ai = psx_mod_read_word(m);
        moby_copy(r.body[b], m + 8, RI_BODY);
        if (in_ram(ai)) moby_copy(r.mind + ripto_mind_at[b], ai, ripto_mind_len[b]);
    }
    const uint32_t gulp_ai = psx_mod_read_word(ripto_moby(RI_GULP));
    const uint32_t target = in_ram(gulp_ai) ? psx_mod_read_word(gulp_ai + 0x88) : 0;
    for (int k = 0; k < RI_ORBS && r.n < RI_LISTED; ++k) {
        const RiptoOrb* o = &ripto.orb[k];
        if (!ripto_there(o) || !in_ram(psx_mod_read_word(o->m))) continue;
        r.orb[r.n].id = o->id;
        for (int c = 0; c < 3; ++c) r.orb[r.n].pos[c] = rd(o->m + 12 + 4 * (uint32_t)c);
        moby_copy(r.orb[r.n].look, o->m + 0x3C, RI_LOOK);
        moby_copy(r.orb[r.n].mind, psx_mod_read_word(o->m), RI_ORB_MIND);
        if (o->m == target) r.target = o->id;
        ++r.n;
    }
    spyro_mp_net_send_msg(&r, (int)(offsetof(RiptoRoom, orb) + r.n * sizeof r.orb[0]));
}

static void ripto_receive(const uint8_t* msg, int len, int from) {
    const int me = spyro_mp_net_my_slot();
    if (len < 4 || from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == me) return;
    if (msg[2] == RI_WON) {
        if (ripto.won_until <= g_frame) ripto.win = g_frame ? g_frame : 1;
        return;
    }
    if (!ripto.loaded || ripto.reload) return;
    if (msg[2] == RI_TAKE && len == sizeof(RiptoTake)) {
        RiptoTake t;
        memcpy(&t, msg, sizeof t);
        if (t.id) ripto_taken(t.id, from);
        return;
    }
    if (msg[2] != RI_ROOM || len < (int)offsetof(RiptoRoom, orb) || len > (int)sizeof(RiptoRoom)) return;
    RiptoRoom r;
    memset(&r, 0, sizeof r);
    memcpy(&r, msg, (size_t)len);
    if (r.n > RI_LISTED || len != (int)(offsetof(RiptoRoom, orb) + r.n * sizeof r.orb[0])) return;
    const uint32_t ai = psx_mod_read_word(ripto_moby(RI_RIPTO));
    const int theirs = ripto_part(r.mind[ripto_mind_at[RI_RIPTO] + 6]), ours = ripto_part(psx_mod_read_byte(ai + 6));
    if (theirs < ours) {                    /* they are behind: we show them the way */
        if (r.term >= ripto.term) ripto.term = (uint16_t)(r.term + 1);
        return;
    }
    if (theirs == ours || !ripto.lead) {
        if (ripto.lead) {
            if (r.term < ripto.term || (r.term == ripto.term && from > me)) return;
        } else if (theirs == ours && (r.term < ripto.term ||
                   (r.term == ripto.term && ripto.leader >= 0 && from > ripto.leader && g_frame - ripto.heard < 45))) return;
    }
    ripto.lead = 0;
    ripto.leader = from;
    ripto.term = r.term;
    ripto.heard = g_frame;
    ripto.room = r;
    ripto.fresh = 1;
}

/* ---- each tick, before the native update ---- */

static void ripto_take_lead(uint16_t term) {
    ripto.lead = 1;
    ripto.leader = spyro_mp_net_my_slot();
    ripto.term = term;
    ripto.since = g_frame;
    ripto.fresh = 0;
}

static void ripto_load(void) {
    const unsigned won = ripto.won_until, win = ripto.win;
    memset(&ripto, 0, sizeof ripto);
    ripto.won_until = won;
    ripto.win = win;
    ripto.loaded = 1;
    ripto.base = g_base;
    ripto.leader = -1;
    ripto.heard = g_frame;
    ripto.hp = (int8_t)psx_mod_read_byte(psx_mod_read_word(ripto_moby(RI_RIPTO)) + 4);
    ripto.spyro_orbs = rd(RI_SPYRO_ORBS);
    ripto.ripto_orbs = rd(RI_RIPTO_ORBS);
}

/* Ends this part of the fight without its scene: state 0x63 as the director
 * leaves it (0x80088070). The native code then sets up the next one. */
static void ripto_skip_to(uint32_t ai, uint8_t phase) {
    const uint32_t m = ripto_moby(RI_RIPTO);
    ripto_drop_lights(ai);
    ripto_hush(m, ai + 0x6C);
    psx_mod_write_byte(ai + 6, phase);
    psx_mod_write_byte(m + 0x48, RI_SCENE);
    psx_mod_write_byte(m + 0x49, 1);
}

static void ripto_apply_body(int b) {
    const uint32_t m = ripto_moby(b), ai = psx_mod_read_word(m);
    const uint8_t state = ripto.room.body[b][0x48 - 8];
    if (gone_byte(m) || state >= 0xFD || !in_ram(ai)) return;
    moby_wear(m, ripto.room.body[b], psx_mod_read_byte(m + 0x48) == state);
    for (uint32_t off = 0; off < ripto_mind_len[b]; ++off)
        if (!ripto_private(b, off)) psx_mod_write_byte(ai + off, ripto.room.mind[ripto_mind_at[b] + off]);
}

static uint32_t ripto_room_word(int b, int off) {
    uint32_t w;
    memcpy(&w, ripto.room.mind + ripto_mind_at[b] + off, 4);
    return w;
}

static void ripto_apply_room(void) {
    const RiptoRoom* r = &ripto.room;
    const uint32_t m = ripto_moby(RI_RIPTO), ai = psx_mod_read_word(m), gulp_ai = psx_mod_read_word(ripto_moby(RI_GULP));
    const uint8_t phase = psx_mod_read_byte(ai + 6), theirs = r->mind[ripto_mind_at[RI_RIPTO] + 6];
    const uint8_t state = r->body[RI_RIPTO][0x48 - 8];
    ripto.fresh = 0;
    ripto.known = 1;
    if (ripto_between(psx_mod_read_byte(m + 0x48))) return;         /* our own scene goes on */
    if (ripto_part(theirs) > ripto_part(phase)) {
        ripto_skip_to(ai, (uint8_t)(ripto_part(phase) + 2));
        return;
    }
    if (ripto_between(state)) {
        /* This part is over. Everyone watches the scene. */
        ripto_drop_lights(ai);
        ripto_hush(m, ai + 0x6C);
        psx_mod_write_byte(ai + 4, r->mind[ripto_mind_at[RI_RIPTO] + 4]);
        psx_mod_write_byte(ai + 6, theirs);
        psx_mod_write_byte(m + 0x48, RI_LEAVING);
        return;
    }
    for (int b = 0; b < RI_BODIES; ++b) ripto_apply_body(b);
    for (int k = 0; k < 4; ++k) if (ripto_path(k)) wr16(ripto_path(k), r->path[k]);
    if (!ripto_room_word(RI_RIPTO, 0x2C) && psx_mod_read_word(ai + 0x2C)) ripto_drop_lights(ai);
    if (state != 0x40) ripto_hush(m, ai + 0x6C);
    if (in_ram(gulp_ai) && !gone_byte(ripto_moby(RI_GULP))) {
        if (!ripto_room_word(RI_GULP, 0x4C) && psx_mod_read_word(gulp_ai + 0x4C)) ripto_drop_bombs(gulp_ai);
        const RiptoOrb* o = ripto_find(r->target);
        psx_mod_write_word(gulp_ai + 0x88, o && ripto_there(o) ? o->m : 0);
    }
    psx_mod_write_word(RI_RIPTO_ORBS, r->ripto_orbs);
    ripto_apply_orbs(r);
}

/* Links to local actors that have gone since: a native Despawn or write there
 * would hit whatever has the slot now. */
static void ripto_check_links(uint32_t ai) {
    for (uint32_t k = 0; k < 4; ++k) {
        const uint32_t m = psx_mod_read_word(ai + 0x2C + 4 * k);
        if (m && !ripto_live(m, RI_HELPER)) psx_mod_write_word(ai + 0x2C + 4 * k, 0);
    }
    const uint32_t gulp_ai = psx_mod_read_word(ripto_moby(RI_GULP));
    if (gone_byte(ripto_moby(RI_GULP)) || !in_ram(gulp_ai)) return;
    for (uint32_t k = 0; k < 2; ++k) {
        const uint32_t m = psx_mod_read_word(gulp_ai + 0x4C + 4 * k);
        if (m && !ripto_live(m, RI_BOMB)) psx_mod_write_word(gulp_ai + 0x4C + 4 * k, 0);
    }
    const uint32_t orb = psx_mod_read_word(gulp_ai + 0x88);
    if (orb && !ripto_live(orb, RI_ORB)) psx_mod_write_word(gulp_ai + 0x88, 0);
}

/* Did a hit land here on the last native update? */
static int ripto_was_hit(int part, uint32_t ai) {
    const uint8_t bird = psx_mod_read_byte(ripto_moby(RI_BIRD) + 0x48), gulp_now = psx_mod_read_byte(ripto_moby(RI_GULP) + 0x48),
                  state = psx_mod_read_byte(ripto_moby(RI_RIPTO) + 0x48);
    if (part == 2) return bird == 2 && ripto.was[RI_BIRD] != 2;     /* the life goes later, at the end of the animation */
    if ((int8_t)psx_mod_read_byte(ai + 4) < ripto.hp) return 1;
    if (part == 1) return gulp_now == 3 && ripto.was[RI_GULP] != 3;
    return part == 0 && (state == 6 || state == 0xF) && ripto.was[RI_RIPTO] != 6 && ripto.was[RI_RIPTO] != 0xF;
}

static void ripto_tick(const Player* me, const Player* others, int n_others) {
    const uint32_t m = ripto_moby(RI_RIPTO), ai = psx_mod_read_word(m), tick = psx_mod_read_word(W_LEVEL_TICK);
    if (!in_ram(ai) || !psx_mod_read_byte(ai + 8)) return;          /* +8: the native code has set him up */
    if (!ripto.loaded || ripto.reload || ripto.base != g_base || tick < ripto.tick) ripto_load();
    ripto.tick = tick;
    unsigned rank = 0;
    for (int i = 0; i < n_others; ++i) if (others[i].slot < me->slot) ++rank;

    int urgent = 0;
    int part = ripto_part(psx_mod_read_byte(ai + 6)), busy = ripto_between(psx_mod_read_byte(m + 0x48));
    if (!busy && !ripto.lead && ripto.known && ripto_was_hit(part, ai)) {
        ripto_take_lead((uint16_t)(ripto.term + 1));
        urgent = 1;
    } else if (!busy && ripto.lead && ripto_was_hit(part, ai)) urgent = 1;
    /* The last hit of a part landed here just as someone else took the lead. */
    if (busy && !ripto.lead && ripto.known && !ripto_between(ripto.was[RI_RIPTO]) && ripto_part(ripto.room.mind[ripto_mind_at[RI_RIPTO] + 6]) == part &&
        !ripto_between(ripto.room.body[RI_RIPTO][0x48 - 8])) {
        ripto_take_lead((uint16_t)(ripto.term + 1));
        urgent = 1;
    }
    const int behind = ripto.known && ripto_part(ripto.room.mind[ripto_mind_at[RI_RIPTO] + 6]) < part;
    if (!ripto.lead && ((!n_others && !ripto.known) || (!busy && (behind || g_frame - ripto.heard > 45 + 45 * rank)))) {
        ripto_take_lead((uint16_t)(ripto.known ? ripto.term + 1 : 1));
        urgent = 1;
    }
    if (ripto.lead && ripto.term < 2 && psx_mod_read_byte(ai + 9) && g_frame - ripto.since > 60) ripto.term = 2;

    ripto_check_links(ai);
    if (busy) {
        ripto.spyro_orbs = rd(RI_SPYRO_ORBS);
        ripto.ripto_orbs = rd(RI_RIPTO_ORBS);
        /* The director clears the arena for its scene. */
        for (int k = 0; k < RI_ORBS; ++k) if (ripto.orb[k].id && !ripto.orb[k].gone && !ripto_there(&ripto.orb[k])) memset(&ripto.orb[k], 0, sizeof ripto.orb[k]);
    } else ripto_watch_orbs(me);
    if (ripto.fresh && !ripto.lead) {
        ripto_apply_room();
        busy = ripto_between(psx_mod_read_byte(m + 0x48));
        if (ripto.room.heir == me->slot && !busy) {
            ripto_take_lead((uint16_t)(ripto.term + 1));
            urgent = 1;
        }
    }
    part = ripto_part(psx_mod_read_byte(ai + 6));
    if (ripto.win && part < 3 && !busy && tick > 30) ripto_skip_to(ai, 4);  /* the others beat him while we were down */
    if (part >= 3) {
        ripto.won_until = g_frame + 1200;
        ripto.win = 0;
    }
    /* Gulp's own shots can come back to him. Only the leader's count. */
    if (!ripto.lead && part == 1) {
        const uint32_t g = ripto_moby(RI_GULP);
        int back = 0;
        for (int i = g_count; i < W_MAX_MOBYS && psx_mod_read_word(g + 0x18) == 0x100000u; ++i) {
            const uint32_t o = g_base + (uint32_t)i * W_MOBY, type = moby_type(o);
            if (!in_ram(o + W_MOBY) || psx_mod_read_byte(o + 0x48) == 0xFF) break;
            if (gone_byte(o)) continue;
            const Player at = {rd(o + 12), rd(o + 16), rd(o + 20), 0};
            if (dist2(&at, rd(g + 12), rd(g + 16), rd(g + 20)) > 2500LL * 2500) continue;
            if (type == 0x2E6 || type == 0x2E8) back = 1;
            else if (type == W_SHOT_TYPE || type == W_FIREBALL_TYPE) { back = 0; break; }
        }
        if (back) psx_mod_write_word(g + 0x18, 0);
    }
    ripto.hp = (int8_t)psx_mod_read_byte(ai + 4);
    ripto.spyro_orbs = rd(RI_SPYRO_ORBS);
    ripto.ripto_orbs = rd(RI_RIPTO_ORBS);
    for (int b = 0; b < 3; ++b) ripto.was[b] = psx_mod_read_byte(ripto_moby(b) + 0x48);
    if (!n_others) return;

    uint8_t heir = RI_NONE;
    const uint8_t state = ripto.was[RI_RIPTO];
    if (ripto.lead && !busy && part < 3 && g_frame - ripto.since > 45 && !psx_mod_read_word(ai + 0x94) && state != 6 &&
        state != 0xF && ripto.was[RI_GULP] != 3 && ripto.was[RI_BIRD] != 2) {
        const double x = rd(m + 12), y = rd(m + 16);
        double best = 0.5625 * ((me->x - x) * (me->x - x) + (me->y - y) * (me->y - y));     /* 3/4 of our distance */
        for (int i = 0; i < n_others; ++i) {
            const double d = (others[i].x - x) * (others[i].x - x) + (others[i].y - y) * (others[i].y - y);
            if (d < best) { best = d; heir = (uint8_t)others[i].slot; }
        }
    }
    if (ripto.lead && (urgent || g_frame % 4 == 0)) ripto_send_room(heir);
}

/* Runs in every state and level, for the same reason as gulp_always. */
static void ripto_always(uint32_t level, int slot) {
    if (slot < 0) { memset(&ripto, 0, sizeof ripto); return; }
    if (level && level != W_RIPTO) {
        const unsigned won = ripto.won_until;
        if (ripto.loaded || ripto.win) memset(&ripto, 0, sizeof ripto);
        ripto.won_until = won;
    }
    if (ripto.won_until > g_frame && g_frame % 20 == 0) {
        const uint8_t msg[4] = {'V', W_RIPTO, RI_WON, 0};
        spyro_mp_net_send_msg(msg, sizeof msg);
    }
}

static void ripto_reload(void) {
    ripto.reload = 1;
    ripto.lead = 0;
}

/* Who throws what Ripto and Gulp shoot, see actors/shots.c. */
int ripto_leads(void) { return ripto.lead; }

static int ripto_init(openpete_mod_t* self) { return g_mp_api->override_ovl(self, 33u, 0x800881B0u, ripto_spawn); }

static void ripto_reset(void) { memset(&ripto, 0, sizeof ripto); }

static void ripto_frame(const Frame* f) { ripto_always(f->level, f->slot); }

static int ripto_on_receive(const Packet* p) {
    if (p->msg[0] != 'V' || p->len < 4 || p->msg[1] != W_RIPTO) return 0;
    if (ripto_active()) ripto_receive(p->msg, p->len, p->from);
    return 1;
}

static void ripto_on_tick(const Tick* t) {
    if (ripto_active()) ripto_tick(t->me, t->others, t->n_others);
}

static int ripto_on_despawn(CPUState* cpu) { return ripto_active() && despawn_guard(cpu->a0); }

const LevelModule ripto_level = {
    .id = W_RIPTO,
    .bubble = {W_FIREBALL_TYPE, W_FIREBALL_LEN - W_SHOT_HEAD},
    .init = ripto_init,
    .reload = ripto_reload,
    .reset = ripto_reset,
    .frame = ripto_frame,
    .receive = ripto_on_receive,
    .tick = ripto_on_tick,
    .local_actor = ripto_local,
    .on_despawn = ripto_on_despawn,
};
