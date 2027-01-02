/* Cloud Temples. The wizards, Murgen and Agent Zero film, lock, walk or zap the
 * local Spyro, so they run locally. This message carries what they share: which
 * warlocks fell, where the wizard whose scene someone watches is, the bells rung
 * and the trolls frozen. The scene is for whoever dropped the wand or rang the
 * last bell. Whoever starts Agent Zero's walk leads him. The others see a copy
 * that can catch them too, and then the scene is theirs. */
#include "levels.h"

#define W_CLOUD_SPAWN 0x8007EB90u
#define W_CLOUD_GATE_OVERRIDE 30u   /* native demo setup at 0x80074660 */

enum { CT_WIZARDS = 5, CT_LAST = 4, CT_BELLS = 3, CT_TROLLS = 16, CT_ZERO = 22, CT_MURGEN = 32 };
enum { CT_WON_ZERO = 1, CT_WON_BELLS = 2, CT_WON_LAST = 4 };  /* as in the level's flags */
enum { CT_TROLLS_OUT = 8 };         /* in `facts`: Murgen let the first trolls out */
enum { CT_LAST_BELL = 0x80 };      /* in `leads`, above one bit per wizard */
#define W_CLOUD_ORBS  (W_LEVEL_ORBS + 23)
#define W_CLOUD_RUNG  0x80066FECu  /* bells rung */
#define CT_FREEZE     0x1000000u   /* superfreeze damage */
#define CT_MELT       0x10000u     /* fire on ice */
#define CT_ICE        0x271u

typedef struct {
    int32_t pos[3], wand[3];
    uint8_t turn[4], spin[4];      /* moby +0x44 of each */
    uint8_t anim[5];               /* +0x3C */
    uint8_t spare[3];
} CloudWizard;

/* Agent Zero on one client. The highest phase in the room wins. */
enum { CZ_HOME, CZ_WALKS, CZ_CAUGHT, CZ_ARRIVED, CZ_REWARD, CZ_WON };
typedef struct {
    int32_t pos[3];
    uint8_t turn[4];
    uint8_t phase, state, anim, doors;   /* doors he has opened on this walk */
    uint8_t ai[12];                      /* AI +0x2C to +0x37: speeds, timers, turn, doors */
    int32_t away;                        /* from our Spyro to him, or to our copy of him */
    int16_t cursor;                      /* on his path */
    uint8_t hand, crossed;               /* times the walk changed hands; doors one of us went through */
    uint8_t held, spare[3];              /* he caught us and we are still in his sight */
} CloudZero;

typedef struct {
    uint8_t tag, level;
    uint8_t facts, leads;
    uint8_t dead, done, opened;    /* per wizard: its warlock fell, it holds its wand, its way is open */
    uint8_t bells;
    uint16_t frozen, broke;        /* trolls we froze; trolls frozen by others whose ice broke here */
    CloudWizard wizard[CT_WIZARDS];
    CloudZero zero;
} CloudRoom;

static struct {
    CloudRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint32_t base, tick;
    unsigned present;
    uint8_t loaded, reload, dirty, shared;
    int wand[CT_WIZARDS], warlock[CT_WIZARDS];
    unsigned fell[CT_WIZARDS], orphan[CT_WIZARDS];
    unsigned rang, bells_since, taken;
    CloudZero seen;                /* the walk as its leader last showed it */
    int troll[CT_TROLLS], trolls;
    uint32_t ice[CT_TROLLS];
    unsigned sent[CT_TROLLS];      /* when we passed on someone's freeze */
    uint16_t copied, before;       /* frozen because of someone else; asked for by them */
    uint8_t walked, arrived, doors, crossed; /* Agent Zero: he walked for us, he is at the hideout, doors opened here */
    uint8_t caught, hid;           /* he caught us and has not walked since; ticks out of his sight */
    unsigned freed;                /* when that dialogue closed */
} cloud;

static const uint8_t cloud_wizard[CT_WIZARDS] = {1, 35, 36, 38, 56};
static const uint8_t cloud_bell[CT_BELLS] = {23, 25, 27};

static uint32_t cloud_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static uint32_t cloud_ai(int i) { return psx_mod_read_word(cloud_moby(i)); }

static int cloud_active(void) {
    return g_base && g_level == W_CLOUD_TEMPLES && g_count == 206 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_CLOUD_TEMPLES && spyro_mp_net_my_slot() >= 0;
}

static const uint8_t cloud_shut_in[2] = {29, 79};   /* trolls in state 3 until Murgen talks (0x80078508) */
static const uint8_t cloud_step[5] = {11, 12, 13, 14, 15};

static int cloud_local(int i, uint32_t type) {
    /* 0x1C7 wizards and Murgen, 0x1C8 wands, 0x14F bells, 0x1E7 Agent Zero, 0x76
     * the steps the first wizard sets down. */
    if (type == 0x76 || type == 0x1C7 || type == 0x1C8 || type == 0x14F || type == 0x1E7) return 1;
    const uint32_t ai = cloud_ai(CT_ZERO);          /* the three props he opens */
    if (moby_type(cloud_moby(CT_ZERO)) != 0x1E7 || !in_ram(ai)) return 0;
    for (uint32_t k = 0; k < 3; ++k) if (psx_mod_read_word(ai + 0x38 + 4 * k) == (uint32_t)i) return 1;
    return 0;
}

static int cloud_here(int slot) {
    return slot != spyro_mp_net_my_slot() && (cloud.present & (1u << slot)) && cloud.heard[slot] &&
           g_frame - cloud.heard[slot] < 360;
}

static int cloud_company(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (cloud_here(slot)) return 1;
    return 0;
}

static int cloud_other(uint8_t bit) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (cloud_here(slot) && (cloud.peer[slot].leads & bit)) return slot;
    return -1;
}

/* No snapshots of this actor for now: a warlock that fell, a troll in ice, or
 * either with a hit pending (+0x18), which the copy would take as its own. For a
 * troll only the freeze is pending: it never clears a flame it took unfrozen. The
 * horned beasts too: the closest player's copy would wipe the hit or the death. */
static int cloud_held(int i) {
    if (!cloud_active() || cloud.base != g_base || !cloud.loaded) return 0;
    for (int k = 0; k < 2; ++k)
        if (cloud_shut_in[k] == i && psx_mod_read_byte(cloud_moby(i) + 0x48) == 3) return 1;
    for (int j = 0; j < CT_WIZARDS; ++j) if (cloud.warlock[j] == i)
        return ((cloud.room.dead >> j) & 1) || psx_mod_read_word(cloud_moby(i) + 0x18);
    for (int k = 0; k < cloud.trolls; ++k)
        if (cloud.troll[k] == i)
            return (psx_mod_read_word(cloud_moby(i) + 0x18) & CT_FREEZE) || psx_mod_read_byte(cloud_moby(i) + 0x48) == 4 || (((cloud.before | cloud.copied) >> k) & 1);
    if (i < g_count && moby_type(cloud_moby(i)) == 0x1EBu)
        return psx_mod_read_word(cloud_moby(i) + 0x18) || psx_mod_read_byte(cloud_moby(i) + 0x48) == 6;
    return 0;
}

static void cloud_keep(uint32_t address) {           /* as the bells do at 0x80073F84 */
    call_native(0x8004C214u, address, 1, 0x80067414u);
    call_native(0x8004C214u, address, 1, 0x8006718Cu);
}

/* ---- wizards ---- */

static void cloud_load(void) {
    cloud.trolls = 0;
    for (int j = 0; j < CT_WIZARDS; ++j) {
        const uint32_t ai = cloud_ai(cloud_wizard[j]);
        const int wand = in_ram(ai) ? (int)psx_mod_read_word(ai + 0x30) : -1;
        cloud.wand[j] = wand >= 0 && wand < g_count && moby_type(cloud_moby(wand)) == 0x1C8 ? wand : -1;
        cloud.warlock[j] = -1;
    }
    for (int i = 0; i < g_count; ++i) {
        const uint32_t type = moby_type(cloud_moby(i)), ai = g_ai_ptr[i];
        if (type == 0x1EE && cloud.trolls < CT_TROLLS) cloud.troll[cloud.trolls++] = i;
        if (type != 0x1C9 || !in_ram(ai)) continue;
        for (int j = 0; j < CT_WIZARDS; ++j)
            if (cloud.wand[j] >= 0 && psx_mod_read_word(ai + 0x18) == (uint32_t)cloud.wand[j]) cloud.warlock[j] = i;
    }
}

static int cloud_whole(int j) {
    return cloud.wand[j] >= 0 && cloud.warlock[j] >= 0 && in_ram(cloud_ai(cloud_wizard[j]));
}

/* The wand only leaves state 0 on the client whose Spyro hit the warlock. */
static void cloud_wizards_sample(void) {
    CloudRoom* r = &cloud.room;
    for (int j = 0; j < CT_WIZARDS; ++j) {
        if (!cloud_whole(j)) continue;
        const uint8_t bit = (uint8_t)(1u << j);
        const uint32_t m = cloud_moby(cloud_wizard[j]), ai = cloud_ai(cloud_wizard[j]), w = cloud_moby(cloud.wand[j]);
        const uint8_t state = psx_mod_read_byte(m + 0x48), wand = psx_mod_read_byte(w + 0x48);
        const uint8_t before[4] = {r->dead, r->done, r->leads, r->opened};
        if (rd16(ai + 0x34) && (state == 4 || state == 5)) {
            r->done |= bit;
            r->dead |= bit;
            r->opened |= bit;
            r->leads &= (uint8_t)~bit;
        } else {
            if ((r->leads & bit) && state == 0x0B) r->opened |= bit;
            if (gone_byte(cloud_moby(cloud.warlock[j]))) r->dead |= bit;
            if ((wand == 1 || wand == 2) && !(r->leads & bit)) {
                if ((r->dead & bit) && (cloud.fell[j] || cloud_other(bit) >= 0)) psx_mod_write_byte(w + 0x48, W_STATE_COPY);
                else {
                    r->dead |= bit;
                    r->leads |= bit;
                }
            }
        }
        if (r->leads & bit) {
            CloudWizard* z = &r->wizard[j];
            for (uint32_t c = 0; c < 3; ++c) {
                z->pos[c] = rd(m + 12 + 4 * c);
                z->wand[c] = rd(w + 12 + 4 * c);
            }
            for (uint32_t b = 0; b < 4; ++b) {
                z->turn[b] = psx_mod_read_byte(m + 0x44 + b);
                z->spin[b] = psx_mod_read_byte(w + 0x44 + b);
            }
            for (uint32_t b = 0; b < 5; ++b) z->anim[b] = psx_mod_read_byte(m + 0x3C + b);
        }
        if (before[0] != r->dead || before[1] != r->done || before[2] != r->leads || before[3] != r->opened) cloud.dirty = 1;
    }
}

/* The steps fly in state 1 and are set down by 2 (0x800769A8). They run on every
 * client, so a wizard that is done has to have set them down here too. */
static void cloud_steps_tick(void) {
    const CloudRoom* r = &cloud.room;
    for (int j = 0; j < CT_LAST; ++j) {
        const uint8_t bit = (uint8_t)(1u << j);
        if (!cloud_whole(j) || rd(cloud_ai(cloud_wizard[j]) + 0x3C) >= 0) continue;
        if (!(r->done & bit) && (!(r->opened & bit) || (r->leads & bit))) continue;
        for (int k = 0; k < 5; ++k) {
            const uint32_t m = cloud_moby(cloud_step[k]);
            if (moby_type(m) == 0x76 && psx_mod_read_byte(m + 0x48) < 2) psx_mod_write_byte(m + 0x48, 2);
        }
    }
}

/* The trolls Murgen lets out, wherever each of us is. */
static void cloud_shut_in_tick(void) {
    for (int k = 0; k < 2; ++k) {
        const uint32_t m = cloud_moby(cloud_shut_in[k]);
        if (moby_type(m) != 0x1EE) continue;
        if (psx_mod_read_byte(m + 0x48) != 3) cloud.room.facts |= CT_TROLLS_OUT;
        else if (cloud.room.facts & CT_TROLLS_OUT) psx_mod_write_byte(m + 0x48, 0);
    }
}

/* The way it opens, as at 0x80078798 and 0x80078DF0. */
static void cloud_open(int j) {
    const uint32_t wall = psx_mod_read_word(cloud_ai(cloud_wizard[j]) + 0x3C);
    if ((int32_t)wall < 0) {
        if (j != CT_LAST) call_native(0x800392A8u, 0, 2, 0);
    } else if (wall < (uint32_t)g_count && !gone_byte(cloud_moby((int)wall))) {
        psx_mod_write_byte(cloud_moby((int)wall) + 0x49, 1);
        psx_mod_write_byte(cloud_moby((int)wall) + 0x4A, 0xFF); /* at any distance */
    }
}

/* Holds its wand where its scene ends (0x80078E14), without the scene. */
static void cloud_finish(int j) {
    const uint32_t m = cloud_moby(cloud_wizard[j]), ai = cloud_ai(cloud_wizard[j]), w = cloud_moby(cloud.wand[j]);
    const uint32_t end = psx_mod_read_word(ai + 0x38);
    if (psx_mod_read_byte(m + 0x48) == 1 || !in_ram(end)) return;   /* talking to us */
    uint32_t to[3];
    for (uint32_t c = 0; c < 3; ++c) to[c] = psx_mod_read_word(end + 0x0C + 4 * c);
    const double dx = (double)(rd(end + 0x1C) - rd(end + 0x0C)), dy = (double)(rd(end + 0x20) - rd(end + 0x10));
    psx_mod_write_byte(m + 0x46, (uint8_t)(int)(atan2(dy, dx) * 128.0 / 3.14159265358979 + 256.5));
    psx_mod_write_word(ai + 0x30, (uint32_t)cloud.wand[j]);
    wr16(ai + 0x34, 1);
    moby_place(m, to, psx_mod_read_word(m + 0x44));
    psx_mod_write_byte(w + 0x48, 2);
    psx_mod_write_byte(m + 0x48, 4);
    psx_mod_write_byte(m + 0x4A, 0x10);
    moby_anim(m, 4);
    if (j == CT_LAST) {
        psx_mod_write_byte(W_LEVEL_FLAGS, psx_mod_read_byte(W_LEVEL_FLAGS) | CT_WON_LAST);
        psx_mod_write_byte(ai + 2, 1);               /* the orb, for whoever comes to talk */
        psx_mod_write_byte(ai + 5, 0);
        psx_mod_write_byte(m + 0x49, 1);             /* 0 calls the player over (0x80078384) */
    } else {
        psx_mod_write_byte(ai + 2, psx_mod_read_byte(ai + 3));
        psx_mod_write_byte(ai + 5, 0xFF);
    }
    cloud.room.done |= (uint8_t)(1u << j);
    cloud.dirty = 1;
}

/* A warlock someone else beat falls here too. */
static void cloud_drop_warlock(int j) {
    const int i = cloud.warlock[j];
    const uint32_t m = cloud_moby(i);
    if (gone_byte(m)) return;
    if (!cloud.fell[j]) cloud.fell[j] = g_frame ? g_frame : 1;
    if (g_frame - cloud.fell[j] > 150) { despawn_local(i); return; }
    if (psx_mod_read_byte(m + 0x48) == 6) return;
    if (!psx_mod_read_byte(m + 0x51)) psx_mod_write_byte(m + 0x51, 0x80); /* 0: away from our Spyro */
    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
}

static void cloud_wizards_tick(void) {
    CloudRoom* r = &cloud.room;
    const int me = spyro_mp_net_my_slot(), company = cloud_company();
    for (int j = 0; j < CT_WIZARDS; ++j) {
        if (!cloud_whole(j)) continue;
        const uint8_t bit = (uint8_t)(1u << j);
        const uint32_t m = cloud_moby(cloud_wizard[j]), ai = cloud_ai(cloud_wizard[j]), w = cloud_moby(cloud.wand[j]);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        const int leader = cloud_other(bit);
        if (r->done & bit) { cloud.orphan[j] = 0; continue; }
        /* Two hits at once: the lower slot sees the scene, unless ours is on. */
        if ((r->leads & bit) && leader >= 0 && leader < me && state < 2) {
            r->leads &= (uint8_t)~bit;
            cloud.dirty = 1;
        }
        if (r->leads & bit) {
            psx_mod_write_word(ai + 0x30, (uint32_t)cloud.wand[j]);
            if (!gone_byte(cloud_moby(cloud.warlock[j])) &&
                psx_mod_read_byte(cloud_moby(cloud.warlock[j]) + 0x48) != 6) cloud_drop_warlock(j);
            continue;
        }
        /* Without a wand (0x8007825C) it starts nothing. */
        if (state <= 1 || state == W_STATE_COPY)
            psx_mod_write_word(ai + 0x30, company || (r->dead & bit) ? 0xFFFFFFFFu : (uint32_t)cloud.wand[j]);
        if (!(r->dead & bit)) continue;
        cloud_drop_warlock(j);
        int done = 0;
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) done |= cloud_here(slot) && (cloud.peer[slot].done & bit);
        if (done) { cloud_finish(j); continue; }
        if (leader >= 0) {
            const CloudWizard* z = &cloud.peer[leader].wizard[j];
            cloud.orphan[j] = 0;
            if (state == 1) continue;
            psx_mod_write_byte(m + 0x48, W_STATE_COPY);
            psx_mod_write_byte(m + 0x4A, 0xFF);
            moby_anim(m, z->anim[1]);
            moby_glide(m, z->pos, z->turn);
            psx_mod_write_byte(w + 0x48, W_STATE_COPY);
            moby_glide(w, z->wand, z->spin);
            continue;
        }
        /* Whoever dropped the wand is gone. */
        if (!cloud.orphan[j]) cloud.orphan[j] = g_frame ? g_frame : 1;
        if (g_frame - cloud.orphan[j] < 120u + 30u * (unsigned)me) continue;
        if (!(r->opened & bit)) cloud_open(j);
        r->opened |= bit;
        cloud_finish(j);
    }
}

/* ---- bells ---- */

static int cloud_rung(void) {
    int n = 0;
    for (int k = 0; k < CT_BELLS; ++k) n += (cloud.room.bells >> k) & 1;
    return n;
}

static void cloud_bells_sample(void) {
    CloudRoom* r = &cloud.room;
    for (int k = 0; k < CT_BELLS; ++k) {
        const uint8_t bit = (uint8_t)(1u << k);
        if ((r->bells & bit) || psx_mod_read_byte(cloud_moby(cloud_bell[k]) + 0x48) != 1) continue;
        r->bells |= bit;
        cloud.dirty = 1;
        if (!cloud.loaded) continue;                 /* it was rung before this load */
        cloud.rang = g_frame ? g_frame : 1;
        if (r->bells == 7) r->leads |= CT_LAST_BELL;
    }
    if (r->facts & CT_WON_BELLS) r->leads &= (uint8_t)~CT_LAST_BELL;
}

/* Murgen's +0x49: 1, 3 and 5 are a bell he has not answered yet. He calls the
 * player on 3 and 5, so the others go straight to 4 and 6. */
static void cloud_bells_tick(void) {
    CloudRoom* r = &cloud.room;
    const uint32_t m = cloud_moby(CT_MURGEN), ai = cloud_ai(CT_MURGEN);
    if (!in_ram(ai)) return;
    for (int k = 0; k < CT_BELLS; ++k) {
        const uint32_t b = cloud_moby(cloud_bell[k]);
        if (!(r->bells & (1u << k)) || psx_mod_read_byte(b + 0x48)) continue;
        if (cloud.loaded) psx_mod_write_byte(b + 0x45, 0x0A);  /* it swings */
        psx_mod_write_byte(b + 0x48, 1);
        cloud_keep(b + 0x48);
    }
    const int rung = cloud_rung(), mine = cloud.rang && g_frame - cloud.rang < 90;
    const uint8_t step = psx_mod_read_byte(m + 0x49), state = psx_mod_read_byte(m + 0x48);
    psx_mod_write_word(W_CLOUD_RUNG, (uint32_t)rung);
    uint8_t next = step;
    if (rung == 1 && !step) next = 2;
    if (rung == 2 && step < 3 && !mine && state != 1) {
        const uint32_t hint = psx_mod_read_word(ai + 0x3C);
        next = 4;
        psx_mod_write_byte(ai + 2, 4);
        if (hint < (uint32_t)g_count && in_ram(cloud_ai((int)hint))) psx_mod_write_word(cloud_ai((int)hint) + 8, 0);
    }
    if (rung == 3 && !(r->facts & CT_WON_BELLS)) {
        const int other = cloud_other(CT_LAST_BELL);
        if (r->leads & CT_LAST_BELL) { if (step < 5) next = 5; }
        else if (other >= 0) cloud.bells_since = 0;
        else {
            /* Two bells at once, or its ringer left. A recent ringer sees the
             * scene. Otherwise the orb waits here for whoever comes to talk. */
            if (!cloud.bells_since) cloud.bells_since = g_frame ? g_frame : 1;
            const unsigned age = g_frame - cloud.bells_since;
            if (mine && age > 20u + 15u * (unsigned)spyro_mp_net_my_slot()) {
                r->leads |= CT_LAST_BELL;
                cloud.dirty = 1;
            } else if (age > 300) {
                r->facts |= CT_WON_BELLS;
                cloud.dirty = 1;
            }
        }
    }
    if ((r->facts & CT_WON_BELLS) && step < 5 && state != 1) {
        next = 6;
        psx_mod_write_byte(W_LEVEL_FLAGS, psx_mod_read_byte(W_LEVEL_FLAGS) | CT_WON_BELLS);
        psx_mod_write_byte(ai + 2, 2);
        psx_mod_write_byte(ai + 5, 0);
        psx_mod_write_byte(m + 0x48, 4);
        moby_anim(m, 4);
    }
    if (next == step) return;
    psx_mod_write_byte(m + 0x49, next);
    cloud_keep(m + 0x49);
}

/* ---- trolls ---- */

static int cloud_iced(uint32_t m) { return !gone_byte(m) && psx_mod_read_byte(m + 0x48) == 4; }

/* The ice is an actor each client spawns, so a freeze travels as a hit. */
static void cloud_trolls_tick(void) {
    CloudRoom* r = &cloud.room;
    uint16_t theirs = 0, broken = 0;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!cloud_here(slot)) continue;
        theirs |= cloud.peer[slot].frozen;
        broken |= cloud.peer[slot].broke;
    }
    const uint16_t frozen = r->frozen, broke = r->broke;
    for (int k = 0; k < cloud.trolls; ++k) {
        const uint16_t bit = (uint16_t)(1u << k);
        const uint32_t m = cloud_moby(cloud.troll[k]), ai = g_ai_ptr[cloud.troll[k]];
        const uint32_t ice = cloud.ice[k];
        if (gone_byte(m)) {                          /* its ice goes with it */
            if (ice && g_cpu && in_ram(ice) && !gone_byte(ice) && moby_type(ice) == CT_ICE &&
                psx_mod_read_byte(ice + 0x3A) == (uint8_t)cloud.troll[k]) despawn_spawned(ice);
            cloud.ice[k] = 0;
            r->frozen &= (uint16_t)~bit;
            r->broke &= (uint16_t)~bit;
            cloud.copied &= (uint16_t)~bit;
            continue;
        }
        const int iced = cloud_iced(m);
        cloud.ice[k] = iced && in_ram(ai) ? psx_mod_read_word(ai) : 0;
        if (theirs & bit) {
            if (!(cloud.before & bit) && !iced) {
                psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | CT_FREEZE);
                cloud.copied |= bit;
                cloud.sent[k] = g_frame;
            } else if ((cloud.copied & bit) && !iced) {
                /* Too far away it never reads the hit. */
                if (psx_mod_read_word(m + 0x18) & CT_FREEZE) {
                    if (g_frame - cloud.sent[k] > 30) {
                        psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) & ~CT_FREEZE);
                        cloud.copied &= (uint16_t)~bit;
                    }
                } else if (g_frame - cloud.sent[k] > 4) {
                    r->broke |= bit;
                    cloud.copied &= (uint16_t)~bit;
                }
            }
        } else {
            r->broke &= (uint16_t)~bit;
            if ((cloud.copied & bit) && iced) psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | CT_MELT);
            if (!iced) cloud.copied &= (uint16_t)~bit;
        }
        if (iced && !(cloud.copied & bit)) {
            if ((broken & bit) && (r->frozen & bit)) psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | CT_MELT);
            r->frozen |= bit;
        } else r->frozen &= (uint16_t)~bit;
    }
    cloud.before = theirs;
    if (frozen != r->frozen || broke != r->broke) cloud.dirty = 1;
}

/* ---- results ---- */

/* An orb someone else won: our NPC moves on to its next line. */
static void cloud_orbs_tick(void) {
    const uint8_t orbs = psx_mod_read_byte(W_CLOUD_ORBS), given = psx_mod_read_byte(W_LEVEL_FLAGS_GIVEN);
    const uint8_t next = orbs & (uint8_t)~given;
    uint8_t done = 0;
    const uint32_t zero = cloud_moby(CT_ZERO), murgen = cloud_moby(CT_MURGEN), last = cloud_moby(cloud_wizard[CT_LAST]);
    /* With the flag he only talks (0x8007AAAC). As after his reward: nothing left to say. */
    if ((next & CT_WON_ZERO) && !psx_mod_read_byte(zero + 0x48)) {
        if (in_ram(cloud_ai(CT_ZERO))) {
            psx_mod_write_byte(cloud_ai(CT_ZERO) + 2, 1);
            psx_mod_write_byte(cloud_ai(CT_ZERO) + 5, 0xFF);
        }
        done |= CT_WON_ZERO;
    }
    if ((next & CT_WON_BELLS) && (cloud.room.facts & CT_WON_BELLS) && in_ram(cloud_ai(CT_MURGEN)) &&
        psx_mod_read_byte(murgen + 0x48) == 4 && psx_mod_read_byte(cloud_ai(CT_MURGEN) + 5) != 2) done |= CT_WON_BELLS;
    if ((next & CT_WON_LAST) && (cloud.room.done & (1u << CT_LAST)) && in_ram(cloud_ai(cloud_wizard[CT_LAST])) &&
        psx_mod_read_byte(last + 0x48) == 4 && psx_mod_read_byte(cloud_ai(cloud_wizard[CT_LAST]) + 5) != 2) {
        psx_mod_write_byte(cloud_ai(cloud_wizard[CT_LAST]) + 2, 2);
        done |= CT_WON_LAST;
    }
    if (!done) return;
    psx_mod_write_byte(W_LEVEL_FLAGS, psx_mod_read_byte(W_LEVEL_FLAGS) | done);
    psx_mod_write_byte(W_LEVEL_FLAGS_GIVEN, given | done);
}

/* ---- Agent Zero ---- */

#define CT_SIGHT 12000             /* how far he notices someone who is not leading */
#define CT_TRAIL 24000             /* how far behind him a player can be and take the walk over */
#define CT_LEFT  4000              /* a leader further than this can lose the walk to a closer player */

#define CT_GATE   0x10000000
#define CT_HIDDEN 10               /* ticks behind cover before it counts */
#define CT_GRACE  600              /* 20 seconds to hide after being caught */

static int cloud_zero_ok(void) {
    const uint32_t ai = cloud_ai(CT_ZERO);
    return moby_type(cloud_moby(CT_ZERO)) == 0x1E7 && in_ram(ai) && in_ram(psx_mod_read_word(ai + 0x28)) &&
           in_ram(psx_mod_read_word(ai + 0x5C));
}

/* States at 0x8007AAAC: 2, 3, 0x14, 0x15 and 0x16 walk, stop and look back,
 * 0xC, 0x1E and 0x1F catch and zap, 0x28 gives the orb. */
static uint8_t cloud_zero_phase(void) {
    const uint8_t state = psx_mod_read_byte(cloud_moby(CT_ZERO) + 0x48);
    if (psx_mod_read_byte(W_LEVEL_FLAGS) & CT_WON_ZERO) return CZ_WON;
    if (state == 0x28) return CZ_REWARD;
    if (state == 0x0C || state == 0x1E || state == 0x1F) return CZ_CAUGHT;
    if (state == 2 || state == 3 || (state >= 0x14 && state <= 0x16)) return CZ_WALKS;
    return (state == 0 || state == 1) && cloud.arrived ? CZ_ARRIVED : CZ_HOME;
}

static void cloud_zero_sample(void) {
    if (!cloud_zero_ok()) return;
    CloudZero* z = &cloud.room.zero;
    const uint32_t m = cloud_moby(CT_ZERO);
    const uint8_t state = psx_mod_read_byte(m + 0x48), before = z->phase;
    if (state == 0 && cloud.walked) cloud.arrived = 1;       /* the path ended, 0x8007B110 */
    z->phase = cloud_zero_phase();
    cloud.walked = z->phase == CZ_WALKS;
    if (cloud.walked || z->phase == CZ_CAUGHT) cloud.arrived = 0;
    for (uint32_t c = 0; c < 3; ++c) z->pos[c] = rd(m + 12 + 4 * c);
    for (uint32_t b = 0; b < 4; ++b) z->turn[b] = psx_mod_read_byte(m + 0x44 + b);
    z->state = state;
    z->anim = psx_mod_read_byte(m + 0x3D);
    const uint32_t ai = cloud_ai(CT_ZERO);
    z->doors = cloud.walked ? psx_mod_read_byte(ai + 0x37) : 0;
    for (uint32_t b = 0; b < 12; ++b) z->ai[b] = psx_mod_read_byte(ai + 0x2C + b);
    z->cursor = (int16_t)rd16(psx_mod_read_word(ai + 0x28) + 2);
    const double dx = (double)(z->pos[0] - rd(W_SPYRO_ADDR)), dy = (double)(z->pos[1] - rd(W_SPYRO_ADDR + 4)),
                 dz = (double)(z->pos[2] - rd(W_SPYRO_ADDR + 8));
    z->away = psx_mod_read_word(W_STATE_ADDR) ? 0x7FFFFFFF : (int32_t)sqrt(dx * dx + dy * dy + dz * dz);
    if (z->phase != CZ_WALKS && state != W_STATE_COPY) z->hand = 0;
    if (z->phase != CZ_WALKS) psx_mod_write_byte(m + 0x49, 0);   /* a door closed: only the leader loses him */
    if (z->phase != before) cloud.dirty = 1;
}

/* Plays an animation from its start, as the native code does inline. */
static void cloud_zero_play(uint32_t m, uint8_t anim) {
    uint32_t at = psx_mod_read_word(0x80068C94u + 4u * (uint32_t)rd16(m + 0x36));
    uint8_t first = 0;
    if (in_ram(at) && in_ram(at = psx_mod_read_word(at + 0x3C + 4u * anim))) first = psx_mod_read_byte(at);
    psx_mod_write_byte(m + 0x3C, anim);
    psx_mod_write_byte(m + 0x3D, anim);
    psx_mod_write_byte(m + 0x3E, 0);
    psx_mod_write_byte(m + 0x3F, 1);
    psx_mod_write_byte(m + 0x40, first < 2 ? 0 : 0x30);   /* one frame does not play */
}

static uint32_t cloud_zero_door(uint32_t k) {
    const uint32_t i = psx_mod_read_word(cloud_ai(CT_ZERO) + 0x38 + 4 * k);
    return i < (uint32_t)g_count && moby_type(cloud_moby((int)i)) == 0x1F ? cloud_moby((int)i) : 0;
}

/* The doors close by themselves and open from the inside. Only the ones too far
 * away to run need closing for the next walk. */
static void cloud_zero_shut(void) {
    for (uint32_t k = 0; k < 3; ++k) {
        const uint32_t d = cloud_zero_door(k);
        if (!d || !psx_mod_read_byte(d + 0x48)) continue;
        if (in_ram(psx_mod_read_word(d))) psx_mod_write_word(psx_mod_read_word(d) + 0x18, 0x78);
        const double dx = (double)(rd(d + 12) - rd(W_SPYRO_ADDR)), dy = (double)(rd(d + 16) - rd(W_SPYRO_ADDR + 4));
        if (dx * dx + dy * dy < 12000.0 * 12000.0) continue;
        psx_mod_write_byte(d + 0x48, 0);
        psx_mod_write_byte(d + 0x42, 0);
        cloud_zero_play(d, 0);
    }
    cloud.doors = cloud.crossed = 0;
}

/* As at 0x8007AF40. */
static void cloud_zero_open(uint8_t count) {
    for (; cloud.doors < count && cloud.doors < 3; ++cloud.doors) {
        const uint32_t d = cloud_zero_door(cloud.doors);
        if (!d || !in_ram(psx_mod_read_word(d))) continue;
        psx_mod_write_byte(d + 0x48, 1);
        psx_mod_write_byte(d + 0x42, 0);
        cloud_zero_play(d, 1);
        psx_mod_write_word(psx_mod_read_word(d) + 0x18, 0x78);
    }
}

/* An open door (state 2) closes on a timer, AI +0x18, and then we lost him
 * (0x80076404). Going through it clears the timer (0x80076530). One of us going
 * through is enough. */
static void cloud_zero_doors(uint8_t count) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (cloud_here(slot)) cloud.crossed |= cloud.peer[slot].zero.crossed;
    cloud.crossed &= (uint8_t)((1u << (count < 3 ? count : 3)) - 1u);
    for (uint32_t k = 0; k < 3 && k < count; ++k) {
        const uint32_t d = cloud_zero_door(k);
        if (!d || !in_ram(psx_mod_read_word(d)) || psx_mod_read_byte(d + 0x48) != 2) continue;
        const uint32_t timer = psx_mod_read_word(d) + 0x18;
        if (!psx_mod_read_word(timer)) cloud.crossed |= (uint8_t)(1u << k);
        else if (cloud.crossed & (1u << k)) psx_mod_write_word(timer, 0);
    }
    if (cloud.crossed != cloud.room.zero.crossed) cloud.dirty = 1;
    cloud.room.zero.crossed = cloud.crossed;
}

/* The leader stayed behind, or is gone (`from` -1), and we are the closest: the
 * walk goes on as ours. */
static int cloud_zero_take(int from) {
    const CloudZero* z = &cloud.seen;
    const int32_t mine = cloud.room.zero.away;
    if (z->phase != CZ_WALKS || mine > CT_TRAIL) return 0;
    if (from >= 0 && (z->away < CT_LEFT || mine > z->away / 2 || g_frame - cloud.taken < 60)) return 0;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (slot != from && cloud_here(slot) && (cloud.peer[slot].zero.away < mine ||
            (cloud.peer[slot].zero.away == mine && slot < spyro_mp_net_my_slot()))) return 0;
    const uint32_t m = cloud_moby(CT_ZERO), ai = cloud_ai(CT_ZERO);
    for (uint32_t b = 0; b < 12; ++b) psx_mod_write_byte(ai + 0x2C + b, z->ai[b]);
    wr16(psx_mod_read_word(ai + 0x28) + 2, (uint16_t)z->cursor);
    psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_byte(m + 0x49, 0);
    psx_mod_write_byte(m + 0x48, z->state);
    cloud.taken = g_frame;
    cloud.walked = 1;
    cloud.room.zero.hand = (uint8_t)(z->hand + 1);
    cloud.room.zero.phase = CZ_WALKS;
    cloud.room.zero.doors = z->doors;
    cloud.dirty = 1;
    return 1;
}

/* Idle at his desk (0x8007B8B8) or at the end of his path (0x8007A944). */
static void cloud_zero_rest(int arrived, uint8_t state) {
    const uint32_t m = cloud_moby(CT_ZERO), ai = cloud_ai(CT_ZERO);
    uint32_t at = psx_mod_read_word(ai + 0x5C) + 0x0C, to = at + 0x10;
    if (arrived) {
        const uint32_t path = psx_mod_read_word(ai + 0x28);
        const int n = rd16(path);
        if (n < 2 || n > 200) return;
        at = path + 0x0C + 16u * (uint32_t)(n - 1);
        to = path + 0x0C + 16u * (uint32_t)(n - 2);          /* he looks back */
    }
    uint32_t pos[3];
    for (uint32_t c = 0; c < 3; ++c) pos[c] = psx_mod_read_word(at + 4 * c);
    const double dx = (double)(rd(to) - rd(at)), dy = (double)(rd(to + 4) - rd(at + 4));
    const uint32_t yaw = (uint32_t)(int)(atan2(dy, dx) * 128.0 / 3.14159265358979 + 256.5) & 0xFFu;
    moby_place(m, pos, (psx_mod_read_word(m + 0x44) & 0xFF000000u) | yaw << 16);
    if (psx_mod_read_byte(m + 0x3D)) cloud_zero_play(m, 0);
    psx_mod_write_byte(m + 0x4A, 0x10);
    psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_byte(m + 0x48, state);
    cloud.arrived = (uint8_t)arrived;
    cloud.walked = 0;
}

/* Is there a clear line from him, `lift` above his feet, to our Spyro? The
 * line would hit his own body first, so it goes away meanwhile, as the game
 * does at 0x8007B444. The game answers 1 for a clear line and 0 for a wall. */
static int cloud_zero_sees(uint32_t lift) {
    const uint32_t m = cloud_moby(CT_ZERO), z = psx_mod_read_word(m + 0x14), body = psx_mod_read_word(m + 8);
    psx_mod_write_word(m + 0x14, z + lift);
    psx_mod_write_word(m + 8, 0);
    const CPUState saved = *g_cpu;
    g_cpu->a0 = m + 12;
    g_cpu->a1 = W_SPYRO_ADDR;
    g_cpu->a2 = 1;
    g_mp_api->call(g_cpu, 0x8001F618u);
    const int seen = g_cpu->v0 != 0;
    *g_cpu = saved;
    psx_mod_write_word(m + 8, body);
    psx_mod_write_word(m + 0x14, z);
    return seen;
}

/* He sets off when a player he has talked to hides in the region at AI +0x44
 * (0x8007AAF8). Its height out of reach keeps him at his desk. */
static void cloud_zero_gate(int shut) {
    const uint32_t at = cloud_ai(CT_ZERO) + 0x4C, z = psx_mod_read_word(at);
    const int is = rd(at) >= CT_GATE / 2;
    if (is != shut) psx_mod_write_word(at, shut ? z + CT_GATE : z - CT_GATE);
}

/* Whoever he catches gets to finish the dialogue and hide before he walks for
 * someone else. Out of his sight, far away or CT_GRACE later they stop counting. */
static void cloud_zero_hold(void) {
    CloudZero* z = &cloud.room.zero;
    const uint8_t state = psx_mod_read_byte(cloud_moby(CT_ZERO) + 0x48), was = z->held;
    if (z->phase == CZ_CAUGHT) {
        cloud.caught = 1;
        cloud.hid = 0;
        cloud.freed = 0;
    } else if (z->phase != CZ_HOME) cloud.caught = 0;
    z->held = cloud.caught;
    if (cloud.caught && z->phase == CZ_HOME) {
        if (state == 1 || psx_mod_read_byte(cloud_ai(CT_ZERO) + 5) == 1 || psx_mod_read_word(0x8006A1FCu)) {
            cloud.freed = 0;                                  /* still being told off */
        } else if (g_cpu && !psx_mod_read_word(W_STATE_ADDR)) {
            if (!cloud.freed) cloud.freed = g_frame ? g_frame : 1;
            const int hidden = z->away > CT_SIGHT || !cloud_zero_sees(0x1F4);
            if (!hidden) cloud.hid = 0;
            else if (cloud.hid < CT_HIDDEN) ++cloud.hid;
            if (cloud.hid >= CT_HIDDEN) z->held = 0;
            if (g_frame - cloud.freed > CT_GRACE) z->held = cloud.caught = 0;
        }
    }
    if (z->held != was) cloud.dirty = 1;
    int shut = 0;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (cloud_here(slot) && cloud.peer[slot].zero.held) shut = 1;
    cloud_zero_gate(shut);
}

/* The native test against our Spyro (0x8007AFE0 and 0x8007B38C), on the copy. */
static int cloud_zero_catches(uint8_t state) {
    const uint32_t m = cloud_moby(CT_ZERO);
    if (!g_cpu || psx_mod_read_word(W_STATE_ADDR) || psx_mod_read_word(0x8006A1FCu)) return 0;
    if (psx_mod_read_word(m + 0x18) || psx_mod_read_word(W_SPYRO_ADDR + 0x140) == m) return 1;
    if (state != 2 && state != 3 && state != 0x16) return 0;
    const double dx = (double)(rd(W_SPYRO_ADDR) - rd(m + 12)), dy = (double)(rd(W_SPYRO_ADDR + 4) - rd(m + 16));
    if (dx * dx + dy * dy > (double)CT_SIGHT * CT_SIGHT) return 0;
    const int yaw = (int)(atan2(dy, dx) * 128.0 / 3.14159265358979 + 256.5) & 0xFF;
    int off = (yaw - psx_mod_read_byte(m + 0x46)) & 0xFF;
    if (off > 128) off = 256 - off;
    if (off >= 0x1C) return 0;
    return cloud_zero_sees(0x384);                            /* from his eyes */
}

static void cloud_zero_tick(void) {
    if (!cloud_zero_ok()) return;
    const uint32_t m = cloud_moby(CT_ZERO);
    const uint8_t state = psx_mod_read_byte(m + 0x48), mine = cloud.room.zero.phase;
    const int me = spyro_mp_net_my_slot();
    if (mine == CZ_WON) return;
    if (mine != CZ_WALKS && state != W_STATE_COPY) cloud.crossed = cloud.room.zero.crossed = 0;
    cloud_zero_hold();
    int from = -1;
    uint8_t phase = CZ_HOME;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (cloud_here(slot) && (cloud.peer[slot].zero.phase > phase ||
            (phase == CZ_WALKS && cloud.peer[slot].zero.phase == phase &&
             (int8_t)(cloud.peer[slot].zero.hand - cloud.peer[from].zero.hand) > 0)))
            phase = cloud.peer[from = slot].zero.phase;
    if (mine == CZ_WALKS) cloud_zero_doors(psx_mod_read_byte(cloud_ai(CT_ZERO) + 0x37));
    if (phase == CZ_WON && (psx_mod_read_byte(W_CLOUD_ORBS) & CT_WON_ZERO)) {
        if (state != 1) cloud_zero_rest(1, 0);                /* cloud_orbs_tick does the rest */
        return;
    }
    if (state == 1 || mine == CZ_CAUGHT) return;              /* our own talk or scene */
    if (phase == CZ_HOME) {
        if (state == W_STATE_COPY) {
            if (cloud_zero_take(-1)) return;
            cloud_zero_rest(cloud.arrived, 0);
            cloud_zero_shut();
        }
        return;
    }
    if (mine > phase || (mine == phase && mine == CZ_ARRIVED)) return;
    if (mine == phase) {
        const int8_t newer = mine == CZ_WALKS ? (int8_t)(cloud.peer[from].zero.hand - cloud.room.zero.hand) : 0;
        if (newer < 0 || (!newer && me < from)) return;
    }
    if (phase == CZ_ARRIVED) {
        cloud_zero_rest(1, 0);
        return;
    }
    if (phase >= CZ_REWARD) {                                 /* someone else got there first */
        cloud_zero_rest(1, W_STATE_COPY);
        return;
    }
    const CloudZero* z = &cloud.peer[from].zero;
    cloud.seen = *z;
    const int far = state != W_STATE_COPY;
    if (mine == CZ_WALKS) cloud.doors = psx_mod_read_byte(cloud_ai(CT_ZERO) + 0x37);
    cloud.arrived = cloud.walked = 0;
    if (far) psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_byte(m + 0x48, W_STATE_COPY);
    psx_mod_write_byte(m + 0x4A, 0xFF);
    moby_anim(m, z->anim);
    moby_glide(m, z->pos, z->turn);
    if (phase == CZ_CAUGHT) return;
    cloud.caught = 0;                                         /* he walks again */
    if (z->doors < cloud.doors) cloud.doors = 0;
    cloud_zero_open(z->doors);
    cloud_zero_doors(z->doors);
    if (far) return;
    if (!cloud_zero_catches(z->state)) {
        cloud_zero_take(from);
        return;
    }
    psx_mod_write_byte(cloud_ai(CT_ZERO) + 2, 3);             /* "I saw you", 0x8007B02C */
    psx_mod_write_byte(m + 0x48, 0x0C);
    moby_anim(m, 0x0C);
    cloud.room.zero.phase = CZ_CAUGHT;
    cloud.dirty = 1;
}

/* ---- fireballs ---- */

/* The warlocks' fireballs (0x20F, 0x8007C5B4) and what the horned beasts throw
 * (0xAB, 0x80076D1C) are dynamic, and each client throws them at its own Spyro.
 * Only the player closest to the thrower lets him throw. The others show it as
 * a copy that still burns whoever it touches.
 * 0x20F AI: +0 aims, +2 life, +4 height, +8 thrower, +0xC trail. State 1 bursts.
 * 0xAB AI: +0 velocity, +6 life, +0xC ticks until it hits actors, +0xF hurts.
 * State 3 flies, 4 bursts. A dying beast drops one in state 6, on every client. */
#define CT_WARLOCK 0x1C9u
#define CT_BEAST   0x1EBu
#define CT_BALLS   16
enum { FB_NONE, FB_OURS, FB_COPY, FB_DONE };  /* FB_DONE: burst here, its last messages are still coming */
enum { FB_FLIES, FB_BURSTS, FB_HIT };         /* FB_HIT: a copy burnt its player, sent to whoever threw it */

static const struct { uint32_t type; uint8_t flies, bursts, life; } cloud_ball[2] = {
    {0x20Fu, 0, 1, 2}, {0xABu, 3, 4, 6}};

typedef struct {
    uint8_t tag, level, id, what;
    uint8_t slot, thrower;                  /* the player he aimed at, his moby index */
    uint16_t life;
    int32_t pos[3];
    uint8_t turn[4];
    uint8_t ai[16];
    uint8_t rock, spare[3];                 /* index in cloud_ball */
} CloudShot;

static struct {
    uint8_t kind, burst;
    uint32_t moby;
    unsigned heard;
    CloudShot shot;
} s_fire[CT_BALLS];
static uint8_t s_fire_id;
static unsigned s_fire_other[256];          /* when someone else's ball last left this thrower */
static struct { uint8_t yaw, known; } s_fire_face[256]; /* where he looks for whoever owns him */
static uint8_t s_beast_down[256];           /* everyone knows this beast is dying */
static Player s_fire_me, s_fire_players[SPYRO_MP_MAX_PLAYERS];
static int s_fire_n, s_fire_copying;

static void cloud_fire_clear(void) {
    memset(s_fire, 0, sizeof s_fire);
    memset(s_fire_other, 0, sizeof s_fire_other);
    memset(s_fire_face, 0, sizeof s_fire_face);
    memset(s_beast_down, 0, sizeof s_beast_down);
    s_fire_n = 0;
}

static int cloud_thrower(uint32_t m) {
    if (m < g_base || (m - g_base) % W_MOBY || (m - g_base) / W_MOBY >= (uint32_t)g_count) return -1;
    const int i = (int)((m - g_base) / W_MOBY);
    return i < 256 && (moby_type(m) == CT_WARLOCK || moby_type(m) == CT_BEAST) ? i : -1;
}

static int cloud_fire_aims(int i) {
    const uint32_t m = cloud_moby(i);
    return !s_fire_n || we_own_moby(m, &s_fire_me, s_fire_players, s_fire_n);
}

static int cloud_fire_free(void) {
    for (int k = 0; k < CT_BALLS; ++k) if (s_fire[k].kind == FB_NONE) return k;
    return -1;
}

static void cloud_fire_send(int k, uint8_t what) {
    CloudShot* f = &s_fire[k].shot;
    f->what = what;
    spyro_mp_net_send_msg(f, sizeof *f);
}

/* The level's spawn function. */
static void cloud_spawn(CPUState* cpu) {
    const uint8_t rock = cpu->a0 == cloud_ball[1].type;
    int i = (rock || cpu->a0 == cloud_ball[0].type) && !s_fire_copying && cloud_active() && cloud.loaded &&
            cloud.base == g_base ? cloud_thrower(cpu->a1) : -1;
    if (i >= 0 && psx_mod_read_byte(cpu->a1 + 0x48) == 6) i = -1;   /* dying */
    /* A new target does not get a second ball right after someone else's. */
    if (i >= 0 && (!cloud_fire_aims(i) || (s_fire_other[i] && g_frame - s_fire_other[i] < 25))) {
        cpu->v0 = 0;                        /* the native code copes with a full array */
        return;
    }
    g_mp_api->base(cpu);
    const uint32_t m = cpu->v0;
    if (!in_ram(m)) return;
    for (int k = 0; k < CT_BALLS; ++k) {
        if (s_fire[k].kind == FB_NONE || s_fire[k].kind == FB_DONE || s_fire[k].moby != m) continue;
        s_fire[k].shot.life = 0;            /* that one is gone, its slot was reused */
        if (s_fire[k].kind == FB_OURS) cloud_fire_send(k, FB_BURSTS);
        s_fire[k].kind = FB_NONE;
    }
    const int k = i >= 0 ? cloud_fire_free() : -1;
    if (k < 0) return;
    memset(&s_fire[k], 0, sizeof s_fire[k]);
    s_fire[k].kind = FB_OURS;
    s_fire[k].moby = m;
    CloudShot* f = &s_fire[k].shot;
    f->tag = 'F';
    f->level = W_CLOUD_TEMPLES;
    f->id = ++s_fire_id;
    f->slot = (uint8_t)spyro_mp_net_my_slot();
    f->thrower = (uint8_t)i;
    f->rock = rock;
}

/* As at 0x80079658 and 0x8007C098, without aiming at our Spyro. */
static uint32_t cloud_fire_copy(const CloudShot* f) {
    const uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR), slot = psx_mod_read_word(W_SPAWN_NEXT),
                   limit = psx_mod_read_word(W_SPAWN_LIMIT), thrower = cloud_moby(f->thrower);
    if (!g_cpu || fn != W_CLOUD_SPAWN || !in_ram(slot) || !in_ram(limit) ||
        slot < psx_mod_read_word(W_ARRAY_END) || slot >= limit - W_MOBY) return 0;
    const CPUState saved = *g_cpu;
    g_cpu->a0 = cloud_ball[f->rock].type;
    g_cpu->a1 = thrower;
    s_fire_copying = 1;
    g_mp_api->call(g_cpu, fn);
    s_fire_copying = 0;
    const uint32_t m = g_cpu->v0, ai = in_ram(m) ? psx_mod_read_word(m) : 0;
    if (!in_ram(ai)) {
        *g_cpu = saved;
        return 0;
    }
    for (uint32_t c = 0; c < 3; ++c) psx_mod_write_word(m + 12 + 4 * c, (uint32_t)f->pos[c]);
    if (!f->rock) {
        g_cpu->a0 = m + 12;
        g_cpu->a1 = 5;
        g_cpu->a2 = 0x0C;
        g_cpu->a3 = 0x4080E0;
        g_mp_api->call(g_cpu, 0x800502FCu);
        psx_mod_write_word(ai + 0x0C, g_cpu->v0);
        wr16(ai, 0);
        psx_mod_write_word(ai + 4, psx_mod_read_word(thrower + 0x14) + 0xFA);
        psx_mod_write_word(ai + 8, thrower);
    }
    *g_cpu = saved;
    psx_mod_write_byte(m + 0x48, cloud_ball[f->rock].flies);
    return m;
}

static void cloud_fire_receive(const uint8_t* msg, int from) {
    CloudShot in;
    memcpy(&in, msg, sizeof in);
    const int me = spyro_mp_net_my_slot();
    if (in.rock > 1 || !cloud.loaded || cloud.base != g_base || cloud_thrower(cloud_moby(in.thrower)) < 0) return;
    const uint8_t kind = in.what == FB_HIT ? FB_OURS : FB_COPY;
    if (in.slot != (in.what == FB_HIT ? me : from)) return;
    int k = 0;
    while (k < CT_BALLS && !((s_fire[k].kind == kind || (s_fire[k].kind == FB_DONE && kind == FB_COPY)) &&
                             s_fire[k].shot.id == in.id && s_fire[k].shot.slot == in.slot)) ++k;
    if (in.what == FB_HIT) {
        if (k < CT_BALLS) s_fire[k].burst = 1;
        return;
    }
    if (k == CT_BALLS) {
        if (in.what != FB_FLIES || (k = cloud_fire_free()) < 0) return;
        memset(&s_fire[k], 0, sizeof s_fire[k]);
        s_fire[k].kind = FB_COPY;
        s_fire_other[in.thrower] = g_frame ? g_frame : 1;
    }
    s_fire[k].shot = in;
    s_fire[k].heard = g_frame;
    if (in.what == FB_BURSTS) s_fire[k].burst = 1;
}

static int cloud_fire_alive(int k) {
    const uint32_t m = s_fire[k].moby;
    return in_ram(m) && moby_type(m) == cloud_ball[s_fire[k].shot.rock].type &&
           psx_mod_read_byte(m + 0x48) < 0x80 && in_ram(psx_mod_read_word(m));
}

static void cloud_fire_ours(int k) {
    const uint32_t m = s_fire[k].moby;
    CloudShot* f = &s_fire[k].shot;
    if (!cloud_fire_alive(k)) {
        f->life = 0;
        cloud_fire_send(k, FB_BURSTS);
        s_fire[k].kind = FB_NONE;
        return;
    }
    const uint32_t ai = psx_mod_read_word(m);
    if (s_fire[k].burst) psx_mod_write_byte(m + 0x48, cloud_ball[f->rock].bursts);  /* it reached someone else */
    const int bursts = psx_mod_read_byte(m + 0x48) != cloud_ball[f->rock].flies;
    f->life = rd16(ai + cloud_ball[f->rock].life);
    for (uint32_t c = 0; c < 3; ++c) f->pos[c] = rd(m + 12 + 4 * c);
    for (uint32_t b = 0; b < 4; ++b) f->turn[b] = psx_mod_read_byte(m + 0x44 + b);
    for (uint32_t b = 0; b < 16; ++b) f->ai[b] = psx_mod_read_byte(ai + b);
    if (bursts || g_frame % 2 == 0) cloud_fire_send(k, bursts ? FB_BURSTS : FB_FLIES);
    if (bursts) s_fire[k].kind = FB_NONE;
}

static void cloud_fire_show(int k) {
    const CloudShot* f = &s_fire[k].shot;
    if (!s_fire[k].moby) {
        if (s_fire[k].burst || g_frame - s_fire[k].heard > 30 || !(s_fire[k].moby = cloud_fire_copy(f))) {
            s_fire[k].kind = FB_NONE;
            return;
        }
    }
    const uint32_t m = s_fire[k].moby;
    if (!cloud_fire_alive(k)) {
        s_fire[k].kind = FB_DONE;
        return;
    }
    const uint32_t ai = psx_mod_read_word(m);
    if (psx_mod_read_byte(m + 0x48) != cloud_ball[f->rock].flies) {
        int64_t far = 0;
        for (uint32_t c = 0; c < 3; ++c) {
            const int64_t d = (int64_t)rd(m + 12 + 4 * c) - rd(W_SPYRO_ADDR + 4 * c);
            far += d * d;
        }
        if (far < 600LL * 600) {                              /* it burnt our Spyro */
            cloud_fire_send(k, FB_HIT);
            s_fire[k].kind = FB_DONE;
            return;
        }
        psx_mod_write_byte(m + 0x48, cloud_ball[f->rock].flies);  /* only the thrower's decides about walls */
    }
    const int ends = s_fire[k].burst || g_frame - s_fire[k].heard > 30;
    const uint16_t life = s_fire[k].burst ? f->life : 0;
    for (uint32_t c = 0; c < 3; ++c) {
        const int32_t at = rd(m + 12 + 4 * c);
        psx_mod_write_word(m + 12 + 4 * c, (uint32_t)(s_fire[k].burst ? f->pos[c] : at + (f->pos[c] - at) / 2));
    }
    for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(m + 0x44 + b, f->turn[b]);
    if (f->rock) {
        for (uint32_t b = 0; b < 16; ++b) psx_mod_write_byte(ai + b, f->ai[b]);
        psx_mod_write_byte(ai + 0x0C, 8);
    }
    wr16(ai + cloud_ball[f->rock].life, ends ? life : 0xB4);
    if (!ends) return;
    if (f->rock && !life) psx_mod_write_word(m + 12, 0);      /* out of the world: gone without a burst */
    else psx_mod_write_byte(m + 0x48, cloud_ball[f->rock].bursts);
    s_fire[k].kind = FB_DONE;
}

/* A snapshot of a thrower was applied. */
static void cloud_fire_saw(int i, uint32_t type, const uint8_t* src) {
    if (i >= 256 || (type != CT_WARLOCK && type != CT_BEAST)) return;
    s_fire_face[i].yaw = src[0x46];
    s_fire_face[i].known = 1;
}

/* His native update turns him to our Spyro and starts attacks on it. While he is
 * after someone else he keeps facing them, and only their client starts one. */
static void cloud_fire_follow(int i, uint32_t m) {
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    const uint32_t ai = psx_mod_read_word(m);
    if (state >= 6 || !in_ram(ai)) return;
    if (cloud_fire_aims(i)) {
        s_fire_face[i].known = 0;
        return;
    }
    if (s_fire_face[i].known) psx_mod_write_byte(m + 0x46, s_fire_face[i].yaw);
    if (moby_type(m) == CT_BEAST) {
        if (state == 1) psx_mod_write_word(ai + 0x10, 100);   /* 0x8007BF10 */
    } else if (state == 0) wr16(ai + 0x12, 50);               /* 0x80079570 */
}

/* Whoever hits a beast kills it for everyone, whoever is closest to it. */
static void cloud_beast_tick(int i, uint32_t m) {
    if (moby_type(m) != CT_BEAST || gone_byte(m)) return;
    if (psx_mod_read_byte(m + 0x48) != 6) {
        if (!psx_mod_read_word(m + 0x18)) s_beast_down[i] = 0;
        return;
    }
    if (s_beast_down[i]) return;
    s_beast_down[i] = 1;
    const uint8_t msg[] = {'F', W_CLOUD_TEMPLES, (uint8_t)i, 'd'};
    spyro_mp_net_send_msg(msg, sizeof msg);
}

static void cloud_beast_receive(const uint8_t* msg) {
    const uint32_t m = cloud_moby(msg[2]);
    if (!cloud.loaded || cloud.base != g_base || cloud_thrower(m) < 0 || moby_type(m) != CT_BEAST || gone_byte(m) ||
        psx_mod_read_byte(m + 0x48) == 6) return;
    s_beast_down[msg[2]] = 1;
    if (!psx_mod_read_byte(m + 0x51)) psx_mod_write_byte(m + 0x51, 0x80);  /* 0: away from our Spyro */
    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
}

static void cloud_fire_tick(const Player* me, const Player* others, int n) {
    s_fire_me = *me;
    s_fire_n = n < SPYRO_MP_MAX_PLAYERS ? n : SPYRO_MP_MAX_PLAYERS;
    memcpy(s_fire_players, others, (size_t)s_fire_n * sizeof *others);
    for (int i = 0; i < g_count && i < 256; ++i) if (cloud_thrower(cloud_moby(i)) >= 0) {
        cloud_fire_follow(i, cloud_moby(i));
        cloud_beast_tick(i, cloud_moby(i));
    }
    for (int k = 0; k < CT_BALLS; ++k) {
        if (s_fire[k].kind == FB_OURS) cloud_fire_ours(k);
        else if (s_fire[k].kind == FB_COPY) cloud_fire_show(k);
        else if (s_fire[k].kind == FB_DONE && g_frame - s_fire[k].heard > 60) s_fire[k].kind = FB_NONE;
    }
}

/* ---- network ---- */

static void cloud_sample(void) {
    const uint8_t facts = cloud.room.facts, leads = cloud.room.leads;
    cloud.room.facts |= psx_mod_read_byte(W_LEVEL_FLAGS) & (CT_WON_BELLS | CT_WON_LAST);
    cloud_wizards_sample();
    cloud_bells_sample();
    cloud_zero_sample();
    if (facts != cloud.room.facts || leads != cloud.room.leads) cloud.dirty = 1;
}

static void cloud_send(void) {
    cloud.room.tag = 'V';
    cloud.room.level = W_CLOUD_TEMPLES;
    if (spyro_mp_net_send_msg(&cloud.room, sizeof cloud.room)) cloud.dirty = 0;
}

static void cloud_idle_send(void) {
    if (!cloud_active() || !cloud.loaded || cloud.base != g_base) return;
    cloud_sample();
    if (cloud.dirty || g_frame % 15 == 0) cloud_send();
}

static void cloud_reload(void) {
    if (cloud.reload) return;
    cloud.reload = 1;
    cloud.room.leads = 0;
    cloud.room.frozen = cloud.room.broke = 0;
    cloud.room.zero.phase = CZ_HOME;
    cloud.room.zero.held = cloud.caught = 0;
    if (cloud.room.tag) spyro_mp_net_send_msg(&cloud.room, sizeof cloud.room);
}

static void cloud_receive(const uint8_t* msg, int from) {
    CloudRoom in, *r = &cloud.room;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    r->facts |= in.facts & (CT_WON_BELLS | CT_WON_LAST | CT_TROLLS_OUT);
    r->dead |= in.dead & 31;
    r->opened |= in.opened & 31;
    r->bells |= in.bells & 7;
    cloud.peer[from] = in;
    cloud.heard[from] = g_frame ? g_frame : 1;
}

/* We left the room: nobody else will finish what we were shown. */
static void cloud_leave(void) {
    if (cloud.loaded && !cloud.reload && g_cpu && cloud.base == psx_mod_read_word(W_MOBYS_PTR) &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_CLOUD_TEMPLES && psx_mod_read_word(W_LEVEL_TICK) >= cloud.tick) {
        const uint32_t base = g_base;
        g_base = cloud.base;
        for (int j = 0; j < CT_WIZARDS; ++j) {
            const uint8_t bit = (uint8_t)(1u << j);
            if (!cloud_whole(j) || ((cloud.room.done | cloud.room.leads) & bit)) continue;
            psx_mod_write_word(cloud_ai(cloud_wizard[j]) + 0x30, (uint32_t)cloud.wand[j]);
            if (!(cloud.room.dead & bit)) continue;
            if (!(cloud.room.opened & bit)) cloud_open(j);
            cloud_finish(j);
        }
        if (cloud_zero_ok()) cloud_zero_gate(0);
        if (cloud_zero_ok() && psx_mod_read_byte(cloud_moby(CT_ZERO) + 0x48) == W_STATE_COPY)
            cloud_zero_rest(cloud.arrived, 0);
        g_base = base;
    }
    memset(&cloud, 0, sizeof cloud);
    cloud_fire_clear();
}

static void cloud_tick(const Player* me, const Player* others, int n_others, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    cloud.present = 1u << me->slot;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_CLOUD_TEMPLES) cloud.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(cloud.present & (1u << slot))) cloud.heard[slot] = 0;
    if (cloud.present != 1u << me->slot) cloud.shared = 1;
    if (cloud.reload || cloud.base != g_base || tick < cloud.tick) {
        const int alone = !cloud_company();
        cloud.reload = cloud.loaded = 0;
        cloud.rang = cloud.bells_since = 0;
        cloud.copied = cloud.before = 0;
        cloud.walked = cloud.arrived = cloud.doors = cloud.crossed = 0;
        cloud.room.zero.crossed = 0;
        cloud.room.zero.held = cloud.caught = 0;
        cloud.room.zero.phase = CZ_HOME;
        memset(cloud.fell, 0, sizeof cloud.fell);
        cloud_fire_clear();
        memset(cloud.orphan, 0, sizeof cloud.orphan);
        memset(cloud.ice, 0, sizeof cloud.ice);
        cloud.base = g_base;
        cloud.room.leads = cloud.room.done = 0;
        cloud.room.frozen = cloud.room.broke = 0;
        if (alone) memset(&cloud.room, 0, sizeof cloud.room);   /* the native checkpoint decides */
    }
    cloud.tick = tick;
    if (tick < 5) return;
    if (!cloud.loaded) cloud_load();
    cloud_sample();
    cloud_wizards_tick();
    cloud_steps_tick();
    cloud_shut_in_tick();
    if (cloud_company() || cloud.shared) {
        cloud_bells_tick();
        cloud_trolls_tick();
        cloud_zero_tick();
        cloud_orbs_tick();
    }
    cloud.loaded = 1;
    cloud_fire_tick(me, others, n_others);
    if (n && (cloud.dirty || g_frame % (cloud.room.leads & 31 || cloud.room.zero.phase == CZ_WALKS || cloud.room.zero.phase == CZ_CAUGHT ? 3 : 20) == 0)) cloud_send();
}

static int cloud_init(openpete_mod_t* self) { return g_mp_api->override_ovl(self, 28u, W_CLOUD_SPAWN, cloud_spawn); }

/* Actors 28 and 65 have no data of their own. Their pointers alias trolls 29 and 66,
 * and their link to the ice. */
static uint32_t cloud_ai_len(int i, uint32_t m, uint32_t type, uint32_t len) {
    (void)type;
    return i + 1 < g_count && psx_mod_read_word(m) == psx_mod_read_word(m + W_MOBY) ? 0 : len;
}

/* Ours fell through the floor: near us only by its wrong position, and
 * too far to be sent. The other player's is the good one. */
static int cloud_on_keep(const Snapshot* s, const Tick* t, int keep) {
    const uint32_t m = s->moby;
    return keep && s->type == 0x1EEu &&
           dist2(t->me, rd(m + 0x0C), rd(m + 0x10), rd(m + 0x14)) > (int64_t)W_SYNC_DIST * W_SYNC_DIST ? 0 : keep;
}

static void cloud_applied(const Snapshot* s) { cloud_fire_saw(s->index, s->type, s->src); }

static uint32_t cloud_gate_kills(uint32_t local, uint32_t kills) {
    return local >= W_CLOUD_GATE_OVERRIDE && kills < W_CLOUD_GATE_OVERRIDE ? W_CLOUD_GATE_OVERRIDE : kills;
}

static int cloud_awarded(void) { return psx_mod_read_byte(W_CLOUD_ORBS) || psx_mod_read_byte(W_TALISMANS + 23); }

static void cloud_on_leave(unsigned why) {
    (void)why;
    cloud_leave();
}

static void cloud_paused(uint32_t state) {
    if (state == 1 || state == 4) cloud_idle_send();
}

static int cloud_on_receive(const Packet* p) {
    const uint8_t* msg = p->msg;
    if (room_packet(p, W_CLOUD_TEMPLES, sizeof(CloudRoom))) {
        if (cloud_active()) cloud_receive(msg, p->from);
        return 1;
    }
    if (p->len < 4 || msg[0] != 'F' || msg[1] != W_CLOUD_TEMPLES) return 0;
    if (p->len == 4 && msg[3] == 'd') {
        if (cloud_active()) cloud_beast_receive(msg);
    } else if (p->len == sizeof(CloudShot)) {
        if (cloud_active()) cloud_fire_receive(msg, p->from);
    } else return 0;
    return 1;
}

static void cloud_on_tick(const Tick* t) {
    if (cloud_active()) cloud_tick(t->me, t->others, t->n_others, t->peers, t->n_peers);
}

const LevelModule cloud_level = {
    .id = W_CLOUD_TEMPLES,
    .leave = cloud_on_leave,
    .paused = cloud_paused,
    .receive = cloud_on_receive,
    .tick = cloud_on_tick,
    .awarded = cloud_awarded,
    .init = cloud_init,
    .reload = cloud_reload,
    .ai_len = cloud_ai_len,
    .local_actor = cloud_local,
    .held = cloud_held,
    .keep = cloud_on_keep,
    .applied = cloud_applied,
    .gate_kills = cloud_gate_kills,
};
