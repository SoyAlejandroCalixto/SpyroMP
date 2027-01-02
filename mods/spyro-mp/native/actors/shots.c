/* Enemies that shoot, in every level before Cloud Temples (which has its own,
 * levels/cloud.c). See ../ENEMY_PROJECTILES.md.
 *
 * What an enemy throws is a dynamic moby, so it is never streamed: each client
 * threw its own at its own Spyro. Now only the player closest to the enemy lets
 * it throw. The others spawn a copy with the same position and velocity, which
 * the game flies, collides and hurts with as if it were native. A copy that ends
 * on its player tells the thrower's client, which ends the original for everyone.
 * Throws at another actor are the same on every client and stay native. */
#include "actors.h"
#include "../levels/levels.h"

#define SF_SHOTS 128
#define SF_WORDS 6
enum { SF_NONE, SF_OURS, SF_COPY, SF_HELD, SF_DONE };  /* SF_HELD: a rock still in the hand */
enum { SM_FLIES = 1, SM_ENDS, SM_HIT };
enum { SH_STREAM = 1, SH_FACE = 2, SH_HAND = 4, SH_LAUGHS = 8, SH_SOUND = 16 };  /* SH_SOUND: a sound handle in the high half of its word 1 */

typedef struct {
    uint16_t level, shooter, shot;
    uint32_t spawn, site[2];    /* the level's spawn function, and where it returns to after a throw at Spyro */
    uint8_t aim;                /* state the enemy is in when it throws at Spyro */
    uint8_t attack[4];          /* states it enters by looking at the local Spyro */
    uint8_t dying[2];
    uint8_t over;               /* first state of the shot in which it no longer flies */
    uint8_t ends;               /* state that ends it, 0: see shots_end */
    uint8_t words;              /* words of its AI that travel: no pointers, no sound handles */
    uint8_t flags;
} ShotKind;

#define NO 0xFFu
static const ShotKind shot_kind[] = {
    /* Aquaria Towers */
    {W_AQUARIA, 0xA3, 0x11F, 0x80080468u, {0x8007A3ECu}, 1, {1, NO, NO, NO}, {2, 2}, 1, 1, 0x0F, SH_FACE},
    /* Sunny Beach */
    {W_SUNNY, 0xAF, 0x11F, 0x8007FFE0u, {0x8007864Cu}, 3, {10, 2, 3, 4}, {7, 8}, 1, 1, 0x0F, SH_FACE},
    /* Skelos Badlands */
    {W_SKELOS, 0x26, 0x27, 0x80082CC0u, {0x800774D8u}, 4, {4, NO, NO, NO}, {5, 6}, 1, 1, 0x0F, SH_FACE},
    /* Crystal Glacier: snowballs */
    {W_GLACIER, 0x4F, 0x9D, 0x800805A0u, {0x800782ECu}, 1, {1, NO, NO, NO}, {2, 2}, 1, 1, 0x1F, SH_FACE},
    /* Zephyr: bombs thrown, dropped from the air and rolled */
    {W_ZEPHYR, 0xBF, 0xC1, 0x80080B20u, {0x8007D4C8u}, 3, {3, NO, NO, NO}, {6, 6}, 0x62, 0x62, 0x0F, SH_FACE | SH_STREAM},
    {W_ZEPHYR, 0xC0, 0xC1, 0x80080B20u, {0x80074AF4u, 0x80074C50u}, 4, {4, 5, NO, NO}, {0x63, 0x63}, 0x62, 0x62, 0x0F, SH_FACE | SH_STREAM},
    {W_ZEPHYR, 0xC7, 0x14D, 0x80080B20u, {0x80075E90u}, 2, {2, NO, NO, NO}, {3, 3}, 0x62, 0x62, 0x1F, SH_FACE | SH_STREAM},
    /* Scorch: flagkeepers on foot, and monkeys (each client runs its own) */
    {W_SCORCH, 0x1DC, 0x1C5, 0x8007E998u, {0x8007BF54u}, 4, {4, NO, NO, NO}, {6, 6}, 0x40, 0, 0x01, SH_FACE | SH_LAUGHS},
    {W_SCORCH, 0x1A8, 0x1A8, 0x8007E998u, {0x8007ADE4u}, 1, {1, NO, NO, NO}, {NO, NO}, 0x40, 0, 0x0F, 0},
    /* Shady Oasis: rocks */
    {W_SHADY, 0x14C, 0x182, 0x80082EB0u, {0}, 1, {1, NO, NO, NO}, {3, 3}, 0x50, 0x5A, 0x07, SH_FACE | SH_HAND | SH_LAUGHS},
    /* Magma Cone */
    {W_MAGMA, 0x13E, 0x13F, 0x8007FEE0u, {0x8007D128u}, 1, {1, NO, NO, NO}, {2, 2}, 1, 1, 0x0F, SH_FACE},
    /* Fracture Hills: what flies around the earthshapers and comes back */
    {W_FRACTURE, 0x11, 0x8, 0x80080480u, {0x80072350u, 0x80072488u}, 2, {NO, NO, NO, NO}, {NO, NO}, 0x40, 0, 0x0E, SH_STREAM},
    /* Mystic Marsh */
    {W_MARSH, 0x1FC, 0x26F, 0x80081CA8u, {0x8007F118u, 0x8007F158u}, 4, {4, NO, NO, NO}, {2, 2}, 1, 0x63, 0x0F, SH_FACE},
    /* Robotica Farms: robot bees, whose shot is of their own type */
    {W_ROBOTICA, 0x175, 0x175, 0x8007DC98u, {0x8007B348u}, 3, {1, 2, 3, NO}, {6, 7}, 9, 0, 0x0F, SH_FACE},
    /* Metropolis: robots on foot, and saucers. levels/metropolis.c gives the copies
     * their trail and tells everyone which saucers fell. */
    {W_METROPOLIS, 0x291, 0x29E, 0x80081548u, {0x800805E4u}, 0x32, {3, 5, 0x32, 0x33}, {8, 8}, 0x47, 0x5A, 0x30, SH_FACE},
    {W_METROPOLIS, 0x252, 0x1BE, 0x80081548u, {0}, 0x32, {0x32, 0x33, 0x34, NO}, {NO, NO}, 0x47, 0x5A, 0x03, SH_FACE | SH_HAND},
    /* Ripto's Arena: his shots on foot and on Gulp, in the air, and Gulp's rockets and
     * waves. levels/ripto.c decides who throws. */
    {W_RIPTO, 0x2AF, 0x2B7, 0x800881B0u, {0x80080888u, 0x80082DD0u}, 1, {NO, NO, NO, NO}, {NO, NO}, 1, 2, 0x27, SH_STREAM | SH_SOUND},
    {W_RIPTO, 0x2AF, 0x2EB, 0x800881B0u, {0x8007FD34u}, 1, {NO, NO, NO, NO}, {NO, NO}, 1, 2, 0x27, SH_STREAM | SH_SOUND},
    {W_RIPTO, 0x2B0, 0x2DA, 0x800881B0u, {0x800790A4u}, 0x42, {NO, NO, NO, NO}, {NO, NO}, 3, 3, 0x0F, SH_STREAM},
    {W_RIPTO, 0x2B0, 0x2E6, 0x800881B0u, {0x80079614u}, 0x44, {NO, NO, NO, NO}, {NO, NO}, 1, 1, 0x16, SH_STREAM},
};
#undef NO
#define SF_KINDS ((int)(sizeof shot_kind / sizeof *shot_kind))
#define SF_COCONUT 0x1A8u
#define SF_PIPES   0x8u
#define SF_STING   0x175u

/* Overlay id of each level with a row above. */
static const struct { uint32_t overlay, spawn; } shot_level[] = {
    {10, 0x80080468u}, {11, 0x8007FFE0u}, {14, 0x80082CC0u}, {16, 0x800805A0u}, {18, 0x80080B20u},
    {20, 0x8007E998u}, {21, 0x80082EB0u}, {22, 0x8007FEE0u}, {23, 0x80080480u}, {27, 0x80081CA8u},
    {30, 0x8007DC98u}, {31, 0x80081548u}};

typedef struct {
    uint8_t tag, level, what, kind;
    uint16_t id;
    uint8_t slot, thrower;      /* the player it was thrown at, the enemy's moby index */
    int32_t pos[3];
    uint32_t link;              /* +0x1C */
    uint8_t body[20];           /* +0x3C..+0x4F */
    uint32_t ai[SF_WORDS];
} ShotMsg;

static struct {
    uint8_t kind, end, fresh, gone, told;
    uint32_t moby;
    unsigned born, heard, done;
    int32_t last[3];
    ShotMsg shot;
} s_shot[SF_SHOTS];
static struct { uint8_t yaw, state, sub, anim[6]; unsigned at; } s_shot_saw[256];   /* last snapshot of each enemy */
static unsigned s_shot_other[256];              /* when someone else's shot last left this enemy */
static struct { unsigned at, hit; uint8_t known; } s_shot_down[256];   /* its death: when we told or heard about it. hit: a hit is pending */
static uint16_t s_shot_id;
static Player s_shot_me, s_shot_players[SPYRO_MP_MAX_PLAYERS];
static int s_shot_n, s_shot_copying, s_shot_hurt;

static void shots_clear(void) {
    memset(s_shot, 0, sizeof s_shot);
    memset(s_shot_saw, 0, sizeof s_shot_saw);
    memset(s_shot_other, 0, sizeof s_shot_other);
    memset(s_shot_down, 0, sizeof s_shot_down);
    s_shot_n = 0;
}

int shots_active(void) {
    if (!g_base || spyro_mp_net_my_slot() < 0 || psx_mod_read_word(W_LEVEL_ADDR) != (uint32_t)g_level) return 0;
    for (int t = 0; t < SF_KINDS; ++t) if (shot_kind[t].level == g_level) return 1;
    return 0;
}

static uint32_t shot_enemy(int i) { return g_base + (uint32_t)i * W_MOBY; }

static int shot_index(uint32_t m) {
    if (m < g_base || (m - g_base) % W_MOBY) return -1;
    const uint32_t i = (m - g_base) / W_MOBY;
    return i < (uint32_t)g_count && i < 256 ? (int)i : -1;
}

static int shot_find(uint32_t shooter, uint32_t shot) {
    for (int t = 0; t < SF_KINDS; ++t)
        if (shot_kind[t].level == g_level && shot_kind[t].shooter == shooter && (!shot || shot_kind[t].shot == shot)) return t;
    return -1;
}

static int shot_aims(int i) {
    const uint32_t m = shot_enemy(i);
    if (g_level == W_RIPTO) return !s_shot_n || ripto_leads();
    return !s_shot_n || we_own_moby(m, &s_shot_me, s_shot_players, s_shot_n);
}

static int shot_free(void) {
    for (int k = 0; k < SF_SHOTS; ++k) if (s_shot[k].kind == SF_NONE) return k;
    return -1;
}

static void shot_call(uint32_t fn, uint32_t a0, uint32_t a1) {
    if (!g_cpu) return;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = a0;
    g_cpu->a1 = a1;
    g_mp_api->call(g_cpu, fn);
    *g_cpu = saved;
}

static void shot_send(int k, uint8_t what) {
    s_shot[k].shot.what = what;
    spyro_mp_net_send_msg(&s_shot[k].shot, sizeof s_shot[k].shot);
}

/* It is over here. Messages can get lost, so `what` (0: nothing to tell) goes
 * three times, and the entry stays so that late ones do not start it again. */
static void shot_done(int k, uint8_t what) {
    s_shot[k].kind = SF_DONE;
    s_shot[k].done = g_frame;
    s_shot[k].shot.what = what;
    if (what) shot_send(k, what);
}

static int shot_near(int k) {
    int64_t far = 0;
    for (uint32_t c = 0; c < 3; ++c) {
        const int64_t d = (int64_t)s_shot[k].last[c] - rd(W_SPYRO_ADDR + 4 * c);
        far += d * d;
    }
    const int64_t reach = shot_kind[s_shot[k].shot.kind].flags & SH_STREAM ? 1200 : 700;
    return far < reach * reach;
}

/* The level's spawn function. */
void shots_spawn(CPUState* cpu) {
    const uint32_t type = cpu->a0, thrower = cpu->a1, site = cpu->ra;
    int i = -1, t = -1;
    if (!s_shot_copying && s_shot_n && shots_active() && (i = shot_index(thrower)) >= 0) {
        t = shot_find(moby_type(thrower), type);
        if (t >= 0 && !(shot_kind[t].flags & SH_HAND) && site != shot_kind[t].site[0] && site != shot_kind[t].site[1]) t = -1;
        if (t >= 0 && type == SF_COCONUT && psx_mod_read_byte(thrower + 0x49) == 2) t = -1;   /* at a target of its own */
    }
    /* A new target does not get a shot right after someone else's. */
    if (t >= 0 && !(shot_kind[t].flags & SH_HAND) &&
        (!shot_aims(i) || (s_shot_other[i] && g_frame - s_shot_other[i] < 25))) {
        cpu->v0 = 0;                            /* the native code copes with a full array */
        return;
    }
    g_mp_api->base(cpu);
    const uint32_t m = cpu->v0;
    if (!in_ram(m)) return;
    for (int k = 0; k < SF_SHOTS; ++k)          /* its slot was reused */
        if (s_shot[k].moby == m && s_shot[k].kind != SF_NONE && s_shot[k].kind != SF_DONE) s_shot[k].gone = 1;
    const int k = t >= 0 ? shot_free() : -1;
    if (k < 0) return;
    memset(&s_shot[k], 0, sizeof s_shot[k]);
    s_shot[k].kind = shot_kind[t].flags & SH_HAND ? SF_HELD : SF_OURS;
    s_shot[k].moby = m;
    s_shot[k].born = g_frame;
    ShotMsg* f = &s_shot[k].shot;
    f->tag = 'F';
    f->level = (uint8_t)g_level;
    f->kind = (uint8_t)t;
    f->id = ++s_shot_id;
    f->slot = (uint8_t)spyro_mp_net_my_slot();
    f->thrower = (uint8_t)i;
}

static void shot_put(uint32_t m, const ShotMsg* f, int all) {
    const uint32_t ai = psx_mod_read_word(m);
    for (uint32_t b = 0; b < 20; ++b)
        if ((all && b != 0x11) || (b >= 8 && b <= 10) || b == 12) psx_mod_write_byte(m + 0x3C + b, f->body[b]);
    for (uint32_t w = 0; w < SF_WORDS; ++w)
        if (w == 1 && shot_kind[f->kind].flags & SH_SOUND) wr16(ai + 4, (uint16_t)f->ai[1]);
        else if ((shot_kind[f->kind].words >> w & 1) && f->ai[w] >> 24 != 0x80) psx_mod_write_word(ai + 4 * w, f->ai[w]);
}

/* Where an enemy keeps the pointer to the shot in its hands. */
static uint32_t shot_hand(const ShotKind* t) { return t->shot == MT_BALL ? 0x3C : 0x14; }

static uint32_t shot_copy(const ShotMsg* f) {
    const ShotKind* t = &shot_kind[f->kind];
    const uint32_t thrower = shot_enemy(f->thrower), mind = psx_mod_read_word(thrower);
    uint32_t m = 0;
    if (t->flags & SH_HAND) {                   /* the rock our copy of the enemy was holding up */
        const uint32_t rock = in_ram(mind) && !gone_byte(thrower) ? psx_mod_read_word(mind + shot_hand(t)) : 0;
        if (in_ram(rock) && moby_type(rock) == t->shot && psx_mod_read_byte(rock + 0x48) < 0x3C && in_ram(psx_mod_read_word(rock))) {
            m = rock;
            psx_mod_write_word(mind + shot_hand(t), 0);
            for (int k = 0; k < SF_SHOTS; ++k) if (s_shot[k].kind == SF_HELD && s_shot[k].moby == m) s_shot[k].kind = SF_NONE;
        }
    }
    if (!m) {
        const uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR), slot = psx_mod_read_word(W_SPAWN_NEXT),
                       limit = psx_mod_read_word(W_SPAWN_LIMIT);
        if (!g_cpu || fn != t->spawn || !in_ram(slot) || !in_ram(limit) ||
            slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return 0;
        const CPUState saved = *g_cpu;
        const uint8_t state = psx_mod_read_byte(thrower + 0x48);
        psx_mod_write_byte(thrower + 0x48, t->aim);     /* some shots are set up from it */
        g_cpu->a0 = t->shot;
        g_cpu->a1 = thrower;
        s_shot_copying = 1;
        g_mp_api->call(g_cpu, fn);
        s_shot_copying = 0;
        m = g_cpu->v0;
        *g_cpu = saved;
        psx_mod_write_byte(thrower + 0x48, state);
        if (!in_ram(m) || !in_ram(psx_mod_read_word(m))) return 0;
    }
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 12 + 4 * c, (uint32_t)f->pos[c]);
    psx_mod_write_word(m + 0x1C, f->link);
    shot_put(m, f, 1);
    if (g_level == W_METROPOLIS) metro_shot_ready(m, thrower);
    relink_bucket(m);
    return m;
}

static int shot_alive(int k) {
    const uint32_t m = s_shot[k].moby;
    return !s_shot[k].gone && in_ram(m) && moby_type(m) == shot_kind[s_shot[k].shot.kind].shot &&
           psx_mod_read_byte(m + 0x48) < 0x80 && in_ram(psx_mod_read_word(m));
}

static int shot_flies(int k) {
    const uint32_t m = s_shot[k].moby;
    const ShotKind* t = &shot_kind[s_shot[k].shot.kind];
    if (t->shot == SF_COCONUT && psx_mod_read_byte(m + 0x49) == 0x0A) return 0;    /* bounced off someone */
    return psx_mod_read_byte(m + 0x48) < t->over;
}

/* Ends a flying shot the way the game does when it reaches someone. */
static void shot_end(int k) {
    const uint32_t m = s_shot[k].moby, ai = psx_mod_read_word(m);
    const ShotKind* t = &shot_kind[s_shot[k].shot.kind];
    if (t->ends) psx_mod_write_byte(m + 0x48, t->ends);
    else if (t->shot == SF_COCONUT) {                   /* 0x8007AA6C */
        psx_mod_write_word(ai, (psx_mod_read_word(ai) + 0x80) & 0xFF);
        psx_mod_write_word(ai + 8, (uint32_t)(-(rd(ai + 8) / 2)));
        psx_mod_write_byte(m + 0x49, 0x0A);
    } else if (t->shot == SF_STING) psx_mod_write_word(ai + 0x0C, 1);     /* its time in the air (0x8007A9AC) */
    else if (t->shot != SF_PIPES) psx_mod_write_word(ai, 1);     /* its last tick */
}

/* A copy reached its player: the enemy reacts as if ours had. */
static void shot_scored(int k) {
    const ShotKind* t = &shot_kind[s_shot[k].shot.kind];
    const uint32_t e = shot_enemy(s_shot[k].shot.thrower), ai = psx_mod_read_word(e);
    if (gone_byte(e) || moby_type(e) != t->shooter || !in_ram(ai)) return;
    const uint8_t state = psx_mod_read_byte(e + 0x48);
    if (t->flags & SH_LAUGHS) {
        if (state != t->dying[0] && state != t->dying[1]) psx_mod_write_byte(e + 0x49, 0x63);
    } else if (t->shot == SF_PIPES && (state == 2 || state == 3)) {    /* 0x80071774 */
        psx_mod_write_byte(e + 0x48, 4);
        psx_mod_write_word(ai + 0x2C, 0);
    }
}

static void shot_ours(int k) {
    ShotMsg* f = &s_shot[k].shot;
    const int stream = shot_kind[f->kind].flags & SH_STREAM;
    if (!shot_alive(k)) {
        shot_done(k, stream || shot_near(k) ? SM_ENDS : 0);
        return;
    }
    const uint32_t m = s_shot[k].moby, ai = psx_mod_read_word(m);
    for (uint32_t c = 0; c < 3; ++c) s_shot[k].last[c] = f->pos[c] = rd(m + 12 + 4 * c);
    if (!shot_flies(k)) {
        shot_done(k, stream || shot_near(k) ? SM_ENDS : 0);
        return;
    }
    if (s_shot[k].end) {
        s_shot[k].end = 0;
        shot_scored(k);
        if (f->kind != shot_find(0x11, SF_PIPES)) {
            shot_end(k);
            shot_done(k, SM_ENDS);
            return;
        }
    }
    const unsigned age = g_frame - s_shot[k].born;
    if (s_shot[k].fresh && age != 4 && !(stream && age % 4 == 0)) return;
    s_shot[k].fresh = 1;
    f->link = psx_mod_read_word(m + 0x1C);
    for (uint32_t b = 0; b < 20; ++b) f->body[b] = psx_mod_read_byte(m + 0x3C + b);
    for (uint32_t w = 0; w < SF_WORDS; ++w) f->ai[w] = shot_kind[f->kind].words >> w & 1 ? psx_mod_read_word(ai + 4 * w) : 0;
    shot_send(k, SM_FLIES);
}

/* A rock leaves the hand in state 0x3C (0x8007BD60), and its own update has it
 * flying (0x46) before the tick ends. Thrown at the local Spyro it counts as a
 * shot, or goes away if someone else is the target. */
static void shot_held(int k) {
    const uint32_t m = s_shot[k].moby, e = shot_enemy(s_shot[k].shot.thrower);
    if (!shot_alive(k) || !s_shot_n) {
        s_shot[k].kind = SF_NONE;
        return;
    }
    if (psx_mod_read_byte(m + 0x48) < 0x3C) return;
    s_shot[k].kind = SF_NONE;
    const uint8_t throws = psx_mod_read_byte(e + 0x48);
    if (throws >= 0x2D && throws <= 0x2F) return;       /* at another actor */
    const int i = s_shot[k].shot.thrower;
    if (!shot_aims(i) || (s_shot_other[i] && g_frame - s_shot_other[i] < 25)) {
        if (g_level == W_METROPOLIS) metro_ball_drop(m);
        else shot_call(0x8004132Cu, m, 0);
        return;
    }
    s_shot[k].kind = SF_OURS;
    s_shot[k].born = g_frame;
    shot_ours(k);
}

static void shot_show(int k) {
    const ShotMsg* f = &s_shot[k].shot;
    const ShotKind* t = &shot_kind[f->kind];
    if (!s_shot[k].moby) {
        if (s_shot[k].end || g_frame - s_shot[k].heard > 30 || !(s_shot[k].moby = shot_copy(f))) {
            shot_done(k, 0);
            return;
        }
        s_shot[k].fresh = 0;
        memcpy(s_shot[k].last, f->pos, sizeof f->pos);
        const uint32_t e = shot_enemy(f->thrower);
        if (t->shot == SF_COCONUT && !gone_byte(e) && !psx_mod_read_byte(e + 0x48)) {   /* its monkey throws */
            psx_mod_write_byte(e + 0x48, 1);
            psx_mod_write_byte(e + 0x49, 0xFF);
            moby_anim(e, 1);
        }
        return;
    }
    if (!shot_alive(k)) {
        shot_done(k, t->shot != SF_PIPES && shot_near(k) ? SM_HIT : 0);
        return;
    }
    const uint32_t m = s_shot[k].moby;
    if (!shot_flies(k)) {
        const int touched = shot_near(k) || (psx_mod_read_word(m + 0x18) & 0x30000u);
        if (touched || !(t->flags & SH_STREAM)) {
            shot_done(k, touched ? SM_HIT : 0);
            return;
        }
        psx_mod_write_byte(m + 0x48, f->body[12]);      /* only the thrower's decides about walls */
        s_shot[k].fresh = 1;
    }
    if (t->shot == SF_PIPES && s_shot_hurt && !s_shot[k].told && shot_near(k)) {
        s_shot[k].told = 1;                             /* this one flies on after hurting */
        shot_send(k, SM_HIT);
    }
    if (t->shot == SF_PIPES) {
        /* Our tree aims its swarm at our Spyro on every tick, so the copy ignores
         * where it was steered and keeps the course of the original. */
        const int late = g_frame - s_shot[k].heard > 12;
        for (uint32_t c = 0; c < 3; ++c) {
            const int32_t go = late ? 0 : (int32_t)f->ai[1 + c];
            psx_mod_write_word(m + 12 + 4 * c, (uint32_t)(s_shot[k].last[c] + go));
            psx_mod_write_word(psx_mod_read_word(m) + 4 + 4 * c, (uint32_t)go);
        }
    }
    if (t->flags & SH_STREAM && s_shot[k].fresh) {
        s_shot[k].fresh = 0;
        for (uint32_t c = 0; c < 3; ++c) {
            const int32_t at = rd(m + 12 + 4 * c);
            psx_mod_write_word(m + 12 + 4 * c, (uint32_t)(s_shot[k].end ? f->pos[c] : at + (f->pos[c] - at) / 2));
        }
        shot_put(m, f, 0);
    }
    for (uint32_t c = 0; c < 3; ++c) s_shot[k].last[c] = rd(m + 12 + 4 * c);
    if (s_shot[k].end) {
        shot_end(k);
        shot_done(k, 0);
    } else if (t->flags & SH_STREAM && g_frame - s_shot[k].heard > 90) {
        shot_call(0x8004132Cu, m, 0);
        shot_done(k, 0);
    }
}

static void shots_receive(const uint8_t* msg, int from) {
    ShotMsg in;
    memcpy(&in, msg, sizeof in);
    if (in.kind >= SF_KINDS || shot_kind[in.kind].level != g_level || in.thrower >= g_count ||
        moby_type(shot_enemy(in.thrower)) != shot_kind[in.kind].shooter) return;
    if (in.slot != (in.what == SM_HIT ? spyro_mp_net_my_slot() : from)) return;
    int k = 0;
    while (k < SF_SHOTS && (s_shot[k].kind == SF_NONE || s_shot[k].kind == SF_HELD || s_shot[k].shot.id != in.id ||
                            s_shot[k].shot.slot != in.slot)) ++k;
    if (in.what == SM_HIT) {
        if (k < SF_SHOTS && s_shot[k].kind == SF_OURS) s_shot[k].end = 1;
        return;
    }
    if (k == SF_SHOTS) {
        if (in.what != SM_FLIES || (k = shot_free()) < 0) return;
        memset(&s_shot[k], 0, sizeof s_shot[k]);
        s_shot[k].kind = SF_COPY;
        s_shot_other[in.thrower] = g_frame ? g_frame : 1;
    } else if (s_shot[k].kind != SF_COPY) return;
    s_shot[k].heard = g_frame;
    s_shot[k].fresh = 1;
    if (in.what == SM_ENDS) {                           /* its last position, the rest as it was */
        memcpy(s_shot[k].shot.pos, in.pos, sizeof in.pos);
        s_shot[k].end = 1;
    } else s_shot[k].shot = in;
}

/* A snapshot of an enemy was applied. */
void shots_saw(int i, uint32_t type, const uint8_t* src) {
    if (i >= 256 || shot_find(type, 0) < 0) return;
    s_shot_saw[i].yaw = src[0x46];
    s_shot_saw[i].state = src[0x48];
    s_shot_saw[i].sub = src[0x49];
    memcpy(s_shot_saw[i].anim, src + 0x3C, 6);
    s_shot_saw[i].at = g_frame ? g_frame : 1;
}

static int shot_attack(const ShotKind* t, uint8_t state) {
    for (int a = 0; a < 4; ++a) if (t->attack[a] == state) return state != 0xFF;
    return 0;
}

/* Its native update turns an enemy to our Spyro and starts attacks on it. While
 * it is after someone else it keeps facing them, and only their client starts one. */
static void shots_follow(int i, const ShotKind* t) {
    const uint32_t m = shot_enemy(i);
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    if (state >= 0x80 || !s_shot_n || state == t->dying[0] || state == t->dying[1]) return;
    if (shot_aims(i)) {
        s_shot_saw[i].at = 0;
        return;
    }
    if (t->shot == SF_COCONUT) {
        const uint8_t sub = psx_mod_read_byte(m + 0x49);
        if (state == 1 && sub != 2 && sub != 0xFF) {
            psx_mod_write_byte(m + 0x48, 0);
            moby_anim(m, 0);
        }
        return;
    }
    if (!(t->flags & SH_FACE) || !s_shot_saw[i].at || g_frame - s_shot_saw[i].at > 120) return;
    psx_mod_write_byte(m + 0x46, s_shot_saw[i].yaw);
    if (!shot_attack(t, state) || shot_attack(t, s_shot_saw[i].state) || s_shot_saw[i].state >= 0x80) return;
    psx_mod_write_byte(m + 0x48, s_shot_saw[i].state);
    psx_mod_write_byte(m + 0x49, s_shot_saw[i].sub);
    for (uint32_t b = 0; b < 6; ++b) psx_mod_write_byte(m + 0x3C + b, s_shot_saw[i].anim[b]);
}

/* Whoever kills an enemy kills it for everyone, however far from it. The copy of
 * a closer player, still alive, would undo the death before its animation ends. */
static void shots_down(int i, const ShotKind* t) {
    const uint32_t m = shot_enemy(i);
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    if (t->dying[0] == 0xFF || state >= 0x80) return;
    if (state != t->dying[0] && state != t->dying[1]) {
        if (s_shot_down[i].known && g_frame - s_shot_down[i].at > 60) s_shot_down[i].known = 0;
        return;
    }
    if (!s_shot_down[i].known) {
        s_shot_down[i].known = 1;
        s_shot_down[i].at = g_frame;
    }
    const unsigned since = g_frame - s_shot_down[i].at;
    if (since != 0 && since != 3 && since != 8) return;
    const uint8_t msg[] = {'F', (uint8_t)g_level, (uint8_t)i, 'd'};
    spyro_mp_net_send_msg(msg, sizeof msg);
}

static void shots_down_receive(const uint8_t* msg) {
    const int i = msg[2], t = i < g_count ? shot_find(moby_type(shot_enemy(i)), 0) : -1;
    const uint32_t m = shot_enemy(i);
    if (t < 0 || gone_byte(m) || shot_kind[t].dying[0] == 0xFF || s_shot_down[i].known) return;
    s_shot_down[i].known = 1;
    s_shot_down[i].at = g_frame - 9;                    /* nothing to repeat */
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    if (state == shot_kind[t].dying[0] || state == shot_kind[t].dying[1]) return;
    if (!psx_mod_read_byte(m + 0x51)) psx_mod_write_byte(m + 0x51, 0x80);   /* 0: away from our Spyro */
    /* The one of Magma Cone only feels a charge. */
    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | (shot_kind[t].shooter == 0x13E ? 0x20000u : 0x10000u));
}

/* A snapshot sent before its sender knew that this enemy is dying, or one that
 * would erase a hit of ours (+0x18) before its update reads it. Not for long: in
 * some states it never does. */
int shots_stale(int i, uint32_t type, const uint8_t* src) {
    if (i >= 256) return 0;
    const int t = shot_find(type, 0);
    if (t < 0) return 0;
    if (!(psx_mod_read_word(shot_enemy(i) + 0x18) & 0x30000u)) s_shot_down[i].hit = 0;
    else {
        if (!s_shot_down[i].hit) s_shot_down[i].hit = g_frame ? g_frame : 1;
        if (g_frame - s_shot_down[i].hit < 10) return 1;
    }
    /* It started to die on this very tick: shots_down has not seen it yet. */
    const uint8_t state = psx_mod_read_byte(shot_enemy(i) + 0x48);
    if (!s_shot_down[i].known && (state == shot_kind[t].dying[0] || state == shot_kind[t].dying[1])) {
        s_shot_down[i].known = 1;
        s_shot_down[i].at = g_frame;                    /* shots_down announces it */
    }
    if (!s_shot_down[i].known || g_frame - s_shot_down[i].at > 40) return 0;
    return src[0x48] != shot_kind[t].dying[0] && src[0x48] != shot_kind[t].dying[1];
}

void shots_tick(const Player* me, const Player* others, int n) {
    static int hurt;
    s_shot_me = *me;
    s_shot_n = n < SPYRO_MP_MAX_PLAYERS ? n : SPYRO_MP_MAX_PLAYERS;
    memcpy(s_shot_players, others, (size_t)s_shot_n * sizeof *others);
    const int now = psx_mod_read_word(W_SPYRO_ADDR + 0x240) != 0;
    s_shot_hurt = now && !hurt;
    hurt = now;
    for (int i = 0; i < g_count && i < 256; ++i) {
        const int t = shot_find(moby_type(shot_enemy(i)), 0);
        if (t < 0) continue;
        /* A snapshot can bring the state that waits for a rock to grow (0x33, or 0x26
         * at another actor) without the rock. It would wait for ever, so it makes one. */
        if (shot_kind[t].flags & SH_HAND) {
            const uint32_t e = shot_enemy(i), ai = psx_mod_read_word(e);
            const uint8_t state = psx_mod_read_byte(e + 0x48);
            if ((state == 0x33 || state == 0x26) && in_ram(ai) && !psx_mod_read_word(ai + shot_hand(&shot_kind[t])))
                psx_mod_write_byte(e + 0x48, state - 1);
        }
        shots_follow(i, &shot_kind[t]);
        if (s_shot_n) shots_down(i, &shot_kind[t]);
    }
    for (int k = 0; k < SF_SHOTS; ++k) {
        const uint8_t kind = s_shot[k].kind;
        if (kind == SF_OURS) shot_ours(k);
        else if (kind == SF_COPY) shot_show(k);
        else if (kind == SF_HELD) shot_held(k);
        else if (kind == SF_DONE) {
            const unsigned since = g_frame - s_shot[k].done;
            if (s_shot[k].shot.what && (since == 3 || since == 8)) shot_send(k, s_shot[k].shot.what);
            if (since > 60) s_shot[k].kind = SF_NONE;
        }
    }
}

int shots_init(openpete_mod_t* self) {
    for (size_t l = 0; l < sizeof shot_level / sizeof *shot_level; ++l)
        if (g_mp_api->override_ovl(self, shot_level[l].overlay, shot_level[l].spawn, shots_spawn) != 0) return -1;
    return 0;
}

void shots_frame(const Frame* f) {
    if (f->slot < 0 || f->state == 3 || f->level != g_level || f->base != g_base) shots_clear();
}

int shots_on_receive(const Packet* p) {
    const uint8_t* msg = p->msg;
    if (p->len < 4 || msg[0] != 'F' || msg[1] != g_level) return 0;
    if (p->len == 4 && msg[3] == 'd') {
        if (shots_active()) shots_down_receive(msg);
    } else if (p->len == sizeof(ShotMsg)) {
        if (shots_active()) shots_receive(msg, p->from);
    } else return 0;
    return 1;
}
