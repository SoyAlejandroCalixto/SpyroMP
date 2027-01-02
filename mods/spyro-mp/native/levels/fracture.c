/* Fracture Hills. The satyrs, the Alchemist, Hunter and the Earthshapers lock,
 * film, zap and reload the local Spyro, so each client runs its own. This
 * message carries what they share: the freed satyrs, how far Hunter's story
 * is, and the pose of the actors someone leads. Whoever talks to the Alchemist
 * or to Hunter leads until it ends, at any distance. The others see a copy,
 * and their hits on an Earthshaper are played on the leader's. Whoever bashes
 * the last one gets Hunter's zap and thanks. */
#include "levels.h"

enum { FR_EARTH = 38, FR_HUNTER = 45, FR_ALCHEMIST = 46, FR_ROCK = 64 };
enum { FR_EARTHS = 7, FR_SATYRS = 6, FR_K_HUNTER = 7, FR_K_ALCHEMIST = 8, FR_ACTORS = 9 }; /* actor slots: 0..6 Earthshapers */
enum { FR_LEAD_ALCHEMIST, FR_LEAD_HUNTER, FR_LEAD_FIGHT, FR_LEADS };
enum { FR_ESCORT = 1, FR_BASHED = 2, FR_THANKED = 4 };  /* facts; the last: Hunter gave the escort orb */
#define FR_SHOWN 0x70u            /* a state the native updates ignore */
#define FR_HELD  0xCB             /* a stage of Hunter's state 1 that does nothing */
#define FR_MIND  0x78             /* AI bytes kept per actor */
#define W_FRACTURE_ORBS  (W_LEVEL_ORBS + 18)
#define W_FRACTURE_SAVE  0x8006718Cu /* 0x8004C214(address, size, list): kept by the next checkpoint */
#define W_FRACTURE_FLAGS 0x80067148u /* bit 2: Hunter is free. His thanks and their orb depend on it */
#define W_FRACTURE_GIVEN 0x80066FF0u /* orbs handed over since the level loaded: 0x8003A0D8 repeats the line of any other */
#define W_HEADBASH       0x8006468Au
#define W_FRACTURE_TALKS 0x8006ABFAu /* one byte each: five satyrs, then two for six */

typedef struct {
    int32_t pos[3];
    uint8_t turn[4], anim[5];     /* moby +0x44 and +0x3C */
    uint8_t state;
    uint8_t zone;                 /* moby +0x52: ListMobys (0x8004399C) skips it while this area is out of sight */
} FracturePose;

typedef struct {
    uint8_t tag, level;
    uint8_t freed, facts;         /* bits that are only ever added */
    uint8_t leads;                /* bit per FR_LEAD_* */
    uint8_t resume;               /* what a reloading leader had: the checkpoint takes it up again */
    uint8_t singing;              /* satyrs the sender is freeing right now */
    uint8_t face, faces;          /* where Hunter looked after his last conversation; how many there were */
    uint8_t gone;                 /* Earthshapers the sender no longer has */
    uint8_t crown;                /* the leader's round ended with a partner's bash: count << 4 | their slot */
    uint8_t shoves[FR_EARTHS], bashes[FR_EARTHS], angle[FR_EARTHS]; /* hits on the leader's */
    FracturePose pose[FR_ACTORS];
    uint8_t drops, next;          /* rounds the sender left by dying, and the slot + 1 that goes on with the last one */
    uint8_t stage, line[2];       /* Hunter's +0x49 and AI +2, +5 */
    uint8_t aim[0x10];            /* his AI +0x58: target, limit and cursor */
    uint8_t route[2][12];         /* where Hunter and the Alchemist are on their paths */
} FractureRoom;

static struct {
    FractureRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint8_t known[SPYRO_MP_MAX_PLAYERS];
    uint16_t fresh[SPYRO_MP_MAX_PLAYERS];
    uint8_t shoves[SPYRO_MP_MAX_PLAYERS][FR_EARTHS], bashes[SPYRO_MP_MAX_PLAYERS][FR_EARTHS]; /* already played */
    uint32_t base, tick;          /* load the actor state below belongs to */
    unsigned present;
    uint8_t loaded, reload, dirty, shared; /* shared: someone else was here during this visit */
    uint8_t puppet, kept;         /* bits per FR_LEAD_*; body and mind are valid */
    uint8_t hidden, opened; /* bits: Earthshapers, terrain animations 0..6 */
    uint8_t body[FR_ACTORS][W_MOBY], mind[FR_ACTORS][FR_MIND], route[2][12];
    unsigned struck[FR_EARTHS];
    uint8_t led;                  /* we led Hunter on the last tick */
    uint8_t heir;                 /* slot + 1 of the partner who bashed the last one of our round */
    uint8_t crowned[SPYRO_MP_MAX_PLAYERS]; /* already played */
    unsigned bashed_at;           /* when we heard that the round was won */
    uint32_t song[FR_SATYRS];     /* level tick our copy of a satyr broke free */
    uint8_t dropped[SPYRO_MP_MAX_PLAYERS]; /* drops already seen */
    uint8_t follows[FR_LEADS];    /* slot + 1 we follow */
    uint8_t renounced;            /* bits: a partner went on with it, our checkpoint no longer counts */
    uint8_t left;                 /* handed over during this life */
    uint16_t arena[2];            /* slots alive around the leader's Hunter and Alchemist */
} fracture;

static const uint8_t fracture_satyrs[FR_SATYRS] = {57, 50, 56, 51, 52, 53};

static uint32_t fracture_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static int fracture_actor(int k) {
    return k == FR_K_HUNTER ? FR_HUNTER : k == FR_K_ALCHEMIST ? FR_ALCHEMIST : FR_EARTH + k;
}

static int fracture_group(int k) {
    return k == FR_K_HUNTER ? FR_LEAD_HUNTER : k == FR_K_ALCHEMIST ? FR_LEAD_ALCHEMIST : FR_LEAD_FIGHT;
}

static uint8_t fracture_byte(int i, uint32_t off) { return psx_mod_read_byte(fracture_moby(i) + off); }

static int fracture_active(void) {
    return g_base && g_level == W_FRACTURE && g_count > 161 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_FRACTURE && spyro_mp_net_my_slot() >= 0;
}

static int fracture_local(int i, uint32_t type) {
    /* Satyrs and their shells. */
    return type == 0x8A || type == 0x1BB || i == FR_ROCK || (i >= FR_EARTH && i <= FR_ALCHEMIST);
}

static int fracture_count(uint8_t bits) {
    int n = 0;
    for (; bits; bits &= (uint8_t)(bits - 1)) ++n;
    return n;
}

/* What this client leads. */
static uint8_t fracture_leads(void) {
    uint8_t bits = 0;
    const uint8_t a = fracture_byte(FR_ALCHEMIST, 0x48), a2 = fracture_byte(FR_ALCHEMIST, 0x49);
    const uint8_t h = fracture_byte(FR_HUNTER, 0x48), h2 = fracture_byte(FR_HUNTER, 0x49);
    /* +0x49: 3 accepted, 0xC8 lost and about to reload, 0xFA done. */
    if (a != FR_SHOWN && (a || a2 == 3 || a2 == 0xC8)) bits |= 1u << FR_LEAD_ALCHEMIST;
    if (a == 3 || a == 5 || a == 6 || (!a && a2 == 0xC8) || (a == 2 && (a2 == 0x64 || a2 == 0x65))) bits |= 1u << FR_LEAD_FIGHT;
    const int round = h == 2 || h == 3 || h == 0x63 || (h == 1 && (h2 == 0x64 || h2 == 0xCA || h2 == FR_HELD));
    if (round) bits |= (1u << FR_LEAD_HUNTER) | (1u << FR_LEAD_FIGHT);
    /* 0xC8 only waits for someone to come close: anyone may take that thanks. */
    else if (h == 10 || (h == 4 && (h2 == 2 || h2 == 3 || h2 == 4 || h2 == 6 || h2 == 7 || h2 == 0xC9)) ||
             (h == 1 && h2 == 7)) bits |= 1u << FR_LEAD_HUNTER;
    return bits;
}

/* Results of our own scripts. Also runs while a dialogue is open: a satyr
 * speaks on the very tick its song ends. */
static void fracture_sample(void) {
    FractureRoom* r = &fracture.room;
    const uint8_t freed = r->freed, facts = r->facts, leads = r->leads, gone = r->gone, singing = r->singing;
    r->singing = 0;
    for (int k = 0; k < FR_SATYRS; ++k) {
        const uint8_t state = fracture_byte(fracture_satyrs[k], 0x48);
        if (state == 2) r->freed |= (uint8_t)(1u << k);
        else if (state == 1 || state == 3 || state == 4) r->singing |= (uint8_t)(1u << k);
    }
    const uint8_t h = fracture_byte(FR_HUNTER, 0x48), h2 = fracture_byte(FR_HUNTER, 0x49);
    if (h == 1 || h == 2 || h == 3 || h == 0x63 || (h == 4 && h2)) {
        r->facts |= FR_ESCORT;
        if (h2 == 0xC8 || h2 == 0xC9 || h2 == 0xFF) r->facts |= FR_BASHED;
        if (h == 2 || h == 3 || (h == 4 && (h2 == 1 || h2 == 3 || h2 == 5))) r->facts |= FR_THANKED;
    }
    r->leads = fracture_leads();
    r->gone = 0;
    for (int k = 0; k < FR_EARTHS; ++k)
        if (gone_byte(fracture_moby(FR_EARTH + k)) && !(fracture.hidden & (1u << k))) r->gone |= (uint8_t)(1u << k);
    if (freed != r->freed || facts != r->facts || leads != r->leads || gone != r->gone ||
        singing != r->singing) fracture.dirty = 1;
}

static uint32_t fracture_route(int k) {
    const uint32_t ai = psx_mod_read_word(fracture_moby(fracture_actor(k)));
    return in_ram(ai) ? psx_mod_read_word(ai + (k == FR_K_HUNTER ? 0x38 : 0x24)) : 0;
}

/* A walk or a round of bashes that someone else can go on with. A defeat,
 * a missed bash and every conversation belong to whoever is in them. */
static int fracture_open_round(uint8_t leads, uint8_t alchemist, uint8_t hunter, uint8_t stage) {
    if ((leads & (1u << FR_LEAD_ALCHEMIST)) && alchemist == 3) return FR_LEAD_ALCHEMIST;
    if ((leads & (1u << FR_LEAD_HUNTER)) &&
        (hunter == 2 || hunter == 3 || (hunter == 1 && (stage == 0x64 || stage == 0xCA || stage == FR_HELD)))) return FR_LEAD_HUNTER;
    return -1;
}

static void fracture_send(void) {
    FractureRoom* r = &fracture.room;
    r->tag = 'V';
    r->level = W_FRACTURE;
    for (int k = 0; k < FR_ACTORS; ++k) {
        const uint32_t m = fracture_moby(fracture_actor(k));
        if (!(r->leads & (1u << fracture_group(k)))) continue;
        for (int c = 0; c < 3; ++c) r->pose[k].pos[c] = rd(m + 12 + 4 * (uint32_t)c);
        for (uint32_t b = 0; b < 4; ++b) r->pose[k].turn[b] = psx_mod_read_byte(m + 0x44 + b);
        for (uint32_t b = 0; b < 5; ++b) r->pose[k].anim[b] = psx_mod_read_byte(m + 0x3C + b);
        r->pose[k].state = psx_mod_read_byte(m + 0x48);
        r->pose[k].zone = psx_mod_read_byte(m + 0x52);
    }
    const uint32_t hunter = fracture_moby(FR_HUNTER), ai = psx_mod_read_word(hunter);
    if (!fracture.left && in_ram(ai)) {
        r->stage = psx_mod_read_byte(hunter + 0x49);
        r->line[0] = psx_mod_read_byte(ai + 2);
        r->line[1] = psx_mod_read_byte(ai + 5);
        for (uint32_t b = 0; b < sizeof r->aim; ++b) r->aim[b] = psx_mod_read_byte(ai + 0x58 + b);
        for (int k = 0; k < 2; ++k) {
            const uint32_t route = fracture_route(FR_K_HUNTER + k);
            for (uint32_t b = 0; b < 12 && in_ram(route); ++b) r->route[k][b] = psx_mod_read_byte(route + b);
        }
    }
    if (spyro_mp_net_send_msg(r, sizeof *r)) fracture.dirty = 0;
}

/* We died. With a partner close by, the round is theirs from here on. */
static void fracture_yield(void) {
    FractureRoom* r = &fracture.room;
    if (!fracture_active() || !fracture.loaded || fracture.base != g_base) return;
    if (!fracture.left) {
        const int g = fracture_open_round(r->leads & ~fracture.puppet, fracture_byte(FR_ALCHEMIST, 0x48),
                                          fracture_byte(FR_HUNTER, 0x48), fracture_byte(FR_HUNTER, 0x49));
        const unsigned others = g < 0 ? 0 : fracture.arena[g == FR_LEAD_ALCHEMIST] & ~(1u << spyro_mp_net_my_slot());
        if (!others) return;
        fracture_send(); /* the last poses */
        r->next = 1;
        while (!(others & (1u << (r->next - 1)))) ++r->next;
        ++r->drops;
        r->leads = 0;
        fracture.left = 1;
        fracture.renounced |= (uint8_t)(1u << g);
        fracture.dirty = 1;
    }
    if (fracture.dirty || g_frame % 8 == 0) fracture_send(); /* messages can get lost */
}

static void fracture_idle_send(void) {
    if (!fracture_active() || !fracture.loaded || fracture.base != g_base) return;
    fracture_sample();
    if (fracture.room.leads & (1u << FR_LEAD_HUNTER)) fracture.led = 1; /* he may be free again when the dialogue closes */
    if (fracture.dirty || g_frame % 15 == 0) fracture_send();
}

/* The level is being loaded again: nobody is led from here any more. */
static void fracture_reload(void) {
    if (fracture.reload) return;
    fracture.reload = 1;
    if (fracture.left) return; /* a partner goes on with it */
    /* Not the fight: until the round starts again, which waits for the retry
     * dialogue, everyone else has live Earthshapers of their own. */
    fracture.room.resume = fracture.room.leads & ~fracture.puppet & ~(1u << FR_LEAD_FIGHT);
    fracture.room.leads = fracture.room.gone = fracture.room.singing = 0;
    if (fracture.room.tag) spyro_mp_net_send_msg(&fracture.room, sizeof fracture.room);
}

static void fracture_receive(const uint8_t* msg, int from) {
    FractureRoom in;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    fracture.room.freed |= in.freed & 0x3F;
    fracture.room.facts |= in.facts & (FR_ESCORT | FR_BASHED | FR_THANKED);
    if ((int8_t)(in.faces - fracture.room.faces) > 0) {
        fracture.room.faces = in.faces;
        fracture.room.face = in.face;
    }
    fracture.peer[from] = in;
    fracture.heard[from] = g_frame;
    fracture.fresh[from] = 0x1FF;
}

static int fracture_here(int slot) {
    return slot != spyro_mp_net_my_slot() && (fracture.present & (1u << slot)) && fracture.heard[slot] &&
           g_frame - fracture.heard[slot] < 180;
}

/* Two claims can cross: the lower slot keeps it. */
static int fracture_leader(int g) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        const uint8_t leads = slot == spyro_mp_net_my_slot() ? fracture.room.leads
                              : fracture_here(slot) ? fracture.peer[slot].leads | fracture.peer[slot].resume : 0;
        if (leads & (1u << g)) return slot;
    }
    return -1;
}

static void fracture_place(uint32_t m, const int32_t to[3]) {
    uint32_t pos[3];
    memcpy(pos, to, sizeof pos);
    moby_place(m, pos, psx_mod_read_word(m + 0x44));
}

static void fracture_keep(void) {
    for (int k = 0; k < FR_ACTORS; ++k) {
        const uint32_t m = fracture_moby(fracture_actor(k)), ai = psx_mod_read_word(m);
        if (!in_ram(ai)) return;
        for (uint32_t off = 0; off < W_MOBY; ++off) fracture.body[k][off] = psx_mod_read_byte(m + off);
        for (uint32_t off = 0; off < FR_MIND; ++off) fracture.mind[k][off] = psx_mod_read_byte(ai + off);
        if (k < FR_K_HUNTER) continue;
        const uint32_t route = psx_mod_read_word(ai + (k == FR_K_HUNTER ? 0x38 : 0x24));
        for (uint32_t off = 0; off < 12 && in_ram(route); ++off)
            fracture.route[k - FR_K_HUNTER][off] = psx_mod_read_byte(route + off);
    }
    fracture.kept = 1;
}

static void fracture_hide(int k) {
    const uint32_t m = fracture_moby(FR_EARTH + k);
    if (gone_byte(m)) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    psx_mod_write_word(m + 0x34, psx_mod_read_word(m + 0x34) | 0xFFFFu);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
    fracture.hidden |= (uint8_t)(1u << k);
}

/* Back to where it was when the level loaded, links excepted. */
static void fracture_rest(int k) {
    const uint32_t m = fracture_moby(fracture_actor(k)), ai = psx_mod_read_word(m);
    const uint8_t* body = fracture.body[k];
    if (!fracture.kept || !in_ram(ai) || body[0x48] >= 0xFDu) return;
    const int gone = gone_byte(m);
    for (uint32_t off = 8; off < W_MOBY; off += 4) {
        uint32_t w;
        memcpy(&w, body + off, 4);
        if (off != 0x34) psx_mod_write_word(m + off, w);
    }
    psx_mod_write_word(m + 0x18, 0);
    for (uint32_t off = 0; off < FR_MIND; ++off) psx_mod_write_byte(ai + off, fracture.mind[k][off]);
    if (gone) {
        const uint32_t cell = ((uint32_t)rd(m + 12) >> 13) + (((uint32_t)rd(m + 16) >> 13) << 5);
        const uint32_t head = psx_mod_read_word(W_BUCKETS) + 4 * cell;
        psx_mod_write_word(m + 0x34, (psx_mod_read_word(m + 0x34) & 0xFFFF0000u) | cell);
        psx_mod_write_word(m + 4, psx_mod_read_word(head));
        psx_mod_write_word(head, m);
    } else {
        int32_t pos[3];
        memcpy(pos, body + 12, sizeof pos);
        fracture_place(m, pos);
    }
    if (k >= FR_K_HUNTER) {
        const uint32_t route = psx_mod_read_word(ai + (k == FR_K_HUNTER ? 0x38 : 0x24));
        for (uint32_t off = 0; off < 12 && in_ram(route); ++off)
            psx_mod_write_byte(route + off, fracture.route[k - FR_K_HUNTER][off]);
    } else fracture.hidden &= (uint8_t)~(1u << k);
}

/* Our claim was the later one. Its conversation is over, but the camera it
 * set stays until released. 17 is the escort's. */
static void fracture_drop_camera(void) {
    if (psx_mod_read_word(0x80067FECu) == 17) psx_mod_write_word(0x80067FECu, 0);
    call_native(0x8001F2E4u, 1, 0, 0);
}

static void fracture_follow(int k, int leader) {
    const uint32_t m = fracture_moby(fracture_actor(k)), ai = psx_mod_read_word(m);
    const FracturePose* p = &fracture.peer[leader].pose[k];
    if (!in_ram(ai)) return;
    uint8_t state = FR_SHOWN;
    if (k < FR_EARTHS) {
        FractureRoom* r = &fracture.room;
        if (fracture.peer[leader].gone & (1u << k)) { fracture_hide(k); return; }
        if (gone_byte(m)) fracture_rest(k);
        /* The native update turns our charge into state 7 with its angle, and
         * a headbash on a stunned one into 0x62. Take them back as hits. */
        const uint8_t was = psx_mod_read_byte(m + 0x48);
        if ((was == 7 || was == 0x5E || was == 0x62) && (!fracture.struck[k] || g_frame - fracture.struck[k] > 12)) {
            if (was == 0x62) ++r->bashes[k];
            else {
                ++r->shoves[k];
                r->angle[k] = psx_mod_read_byte(ai + 0x10);
            }
            fracture.struck[k] = g_frame;
            fracture.dirty = 1;
        }
        if (p->state == 0xA && (!fracture.struck[k] || g_frame - fracture.struck[k] > 30)) {
            state = 0xA;
            psx_mod_write_word(ai + 0x1C, 0xA0); /* the leader's timer decides */
        }
        psx_mod_write_byte(m + 0x47, p->turn[3]);
    }
    if (psx_mod_read_byte(m + 0x48) != state) psx_mod_write_byte(m + 0x48, state);
    /* An Earthshaper's update still has to see the hit our Spyro just made. */
    if (k >= FR_EARTHS) psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_byte(m + 0x4A, 0xFF);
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
    if (fracture.fresh[leader] & (1u << k)) {
        fracture.fresh[leader] &= (uint16_t)~(1u << k);
        for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(m + 0x44 + b, p->turn[b]);
        for (uint32_t b = 0; b < 5; ++b) psx_mod_write_byte(m + 0x3C + b, p->anim[b]);
    }
    psx_mod_write_byte(m + 0x52, p->zone);
    fracture_place(m, to);
}

static void fracture_puppet_tick(int g) {
    const uint8_t bit = (uint8_t)(1u << g);
    const int leader = fracture_leader(g), theirs = leader >= 0 && leader != spyro_mp_net_my_slot();
    if (!fracture.kept) return;
    if (theirs && !(fracture.puppet & bit)) {
        if (fracture.room.leads & bit) {
            for (int k = 0; k < FR_ACTORS; ++k) if (fracture_group(k) == g) fracture_rest(k);
            if (g != FR_LEAD_FIGHT) fracture_drop_camera();
            fracture.room.leads &= (uint8_t)~bit;
        }
        fracture.puppet |= bit;
    } else if (!theirs && (fracture.puppet & bit)) {
        fracture.puppet &= (uint8_t)~bit;
        for (int k = 0; k < FR_ACTORS; ++k) {
            if (fracture_group(k) != g) continue;
            /* After the last bash Hunter stays where he ended. */
            if (k == FR_K_HUNTER && (fracture.room.facts & FR_BASHED)) {
                const uint32_t m = fracture_moby(FR_HUNTER);
                psx_mod_write_byte(m + 0x49, 0xFF);
                psx_mod_write_byte(m + 0x48, 1);
            } else fracture_rest(k);
        }
    }
    if (theirs) for (int k = 0; k < FR_ACTORS; ++k) if (fracture_group(k) == g) fracture_follow(k, leader);
}

/* A satyr of ours started this one. */
static void fracture_note_anim(uint32_t id) {
    if (id <= 6 && fracture.loaded) fracture.opened |= (uint8_t)(1u << id);
}

/* Start animation `id` as at 0x80079A5C, or leave it finished as at 0x800794F0. */
static void fracture_open(int id) {
    if (fracture.opened & (1u << id)) return;
    const uint8_t start[10] = {'A', (uint8_t)id, 0, 0, 0, 0, 0, 0, 0xFC, 0};
    run_anim(start);
    if (!fracture.loaded) call_native(W_ANIM_FRAME, (uint32_t)id, 0x1D, 0);
    fracture.opened |= (uint8_t)(1u << id);
}

/* The animation change most state changes make, as at 0x8007AAD0. */
static void fracture_animate(uint32_t m, uint8_t anim) {
    psx_mod_write_byte(m + 0x3C, psx_mod_read_byte(m + 0x3D));
    psx_mod_write_byte(m + 0x3E, psx_mod_read_byte(m + 0x3F));
    psx_mod_write_byte(m + 0x40, 0x72);
    psx_mod_write_byte(m + 0x3D, anim);
    psx_mod_write_byte(m + 0x3F, 0);
}

/* Someone else burned this satyr: ours breaks out and sings along, without
 * the lock and the camera of states 1, 3 and 4. The native update ignores
 * states 0x71 to 0x73. Lengths as seen in the native scene. */
static void fracture_sing(int k, uint32_t m) {
    const uint32_t ai = psx_mod_read_word(m), tick = psx_mod_read_word(W_LEVEL_TICK);
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    if (!in_ram(ai)) return;
    if (!state) {
        for (int i = 0; i < 20; ++i) { /* shards, as at 0x80079590 */
            const uint32_t shard = moby_spawn(0x98, m);
            if (!shard) break;
            const int16_t rise = (int16_t)rd16(psx_mod_read_word(shard) + 4);
            psx_mod_write_word(shard + 0x14, psx_mod_read_word(shard + 0x14) + (uint32_t)(rise * 2));
            psx_mod_write_byte(shard + 0x48, (uint8_t)(i % 3));
            psx_mod_write_byte(shard + 0x3C, (uint8_t)(i % 3));
        }
        fracture.song[k] = tick;
        psx_mod_write_word(m + 0x18, 0);
        fracture_animate(m, 1);
        psx_mod_write_byte(m + 0x48, 0x71);
    } else if (state == 0x71 && tick - fracture.song[k] >= 36) {
        fracture_animate(m, 3);
        psx_mod_write_byte(m + 0x48, 0x72);
    } else if (state == 0x72 && tick - fracture.song[k] >= 67) {
        fracture_animate(m, 4);
        psx_mod_write_byte(m + 0x48, 0x73);
        psx_mod_write_word(ai + 0x28, 0);
    } else if (state == 0x73) {
        const uint32_t notes = psx_mod_read_word(ai + 0x28);
        /* The native song picks one of these three each time one ends. */
        const uint8_t dance = (uint8_t)(4 + (tick - fracture.song[k] - 67) / 25 % 3);
        if (psx_mod_read_byte(m + 0x3D) != dance) fracture_animate(m, dance);
        if (notes >= 8 || tick - fracture.song[k] < 67 + 8 * notes) return;
        /* The first native note opens the layer and moves the camera when it
         * lands. The singer's message opens ours, so these only fly. */
        const uint32_t note = moby_spawn(0x96, m);
        if (note) psx_mod_write_byte(note + 0x49, 0);
        psx_mod_write_word(ai + 0x28, notes + 1);
    }
}

/* Freed satyrs, the count they share, the temple's layers and their shells.
 * The count is inside satyr 50's AI, reached through each one's AI +0x20. */
static void fracture_satyr_tick(void) {
    const uint32_t ai = psx_mod_read_word(fracture_moby(fracture_satyrs[0]));
    const uint32_t counter = in_ram(ai) ? psx_mod_read_word(ai + 0x20) : 0;
    if (!in_ram(counter)) return;
    uint8_t singing = 0;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (fracture_here(slot)) singing |= fracture.peer[slot].singing;
    /* Whoever was freeing it left or reloaded: the satyr is out all the same. */
    for (int k = 0; k < FR_SATYRS; ++k)
        if (fracture_byte(fracture_satyrs[k], 0x48) >= 0x71 && !(singing & (1u << k))) fracture.room.freed |= (uint8_t)(1u << k);
    uint8_t counted = fracture.room.freed;
    const int n = fracture_count(counted);
    /* The native checkpoint has already opened these. */
    if (!fracture.loaded) {
        const uint32_t had = psx_mod_read_word(counter);
        if (had <= FR_SATYRS) fracture.opened |= (uint8_t)(((1u << had) - 1u) | (had == FR_SATYRS ? 0x40u : 0u));
    }
    for (int k = 0; k < FR_SATYRS; ++k) {
        const uint32_t m = fracture_moby(fracture_satyrs[k]);
        const uint8_t bit = (uint8_t)(1u << k), state = psx_mod_read_byte(m + 0x48);
        if (state == 4) counted |= bit; /* our own song, counted at 0x800798C4 */
        if (state && state < 0x71) continue;
        if (!(fracture.room.freed & bit)) {
            if (singing & bit) fracture_sing(k, m);
            continue;
        }
        /* As at 0x80079550, plus the entry our own finish would add to the
         * checkpoint (0x80079BBC). The list keeps the value of +0x49. */
        psx_mod_write_byte(m + 0x49, 1);
        call_native(0x8004C214u, m + 0x49, 1, W_FRACTURE_SAVE);
        psx_mod_write_byte(m + 0x49, 0);
        psx_mod_write_word(m + 0x18, 0);
        fracture_animate(m, 2);
        psx_mod_write_byte(m + 0x48, 2);
    }
    psx_mod_write_word(counter, (uint32_t)fracture_count(counted));
    for (int k = 0; k < n; ++k) {
        fracture_open(k);
        const uint32_t shell = psx_mod_read_word(ai + 0x34 + 4 * (uint32_t)k);
        if (shell < (uint32_t)g_count && moby_type(fracture_moby((int)shell)) == 0x1BB &&
            !fracture_byte((int)shell, 0x48)) psx_mod_write_byte(fracture_moby((int)shell) + 0x48, 2);
    }
    if (n >= FR_SATYRS) fracture_open(6);
    if (n >= 5) psx_mod_write_byte(W_FRACTURE_TALKS, 1);
    if (n >= FR_SATYRS) {
        psx_mod_write_byte(W_FRACTURE_TALKS + 1, 1);
        psx_mod_write_byte(W_FRACTURE_TALKS + 2, 1);
    }
}

/* Hunter turns to whoever talks to him and stays that way. Between rounds
 * everyone has their own, so the last one to lead him says where he looks. */
static void fracture_face_tick(uint32_t hunter) {
    FractureRoom* r = &fracture.room;
    const uint8_t h = psx_mod_read_byte(hunter + 0x48), h2 = psx_mod_read_byte(hunter + 0x49);
    const int led = fracture.led;
    fracture.led = (r->leads & (1u << FR_LEAD_HUNTER)) != 0;
    if (fracture_leader(FR_LEAD_HUNTER) >= 0 || (r->facts & FR_BASHED) || !((h == 1 || h == 4) && (h2 == 1 || h2 == 5))) return;
    if (led) {
        r->face = psx_mod_read_byte(hunter + 0x46);
        ++r->faces;
        fracture.dirty = 1;
    } else if (r->faces && psx_mod_read_byte(hunter + 0x46) != r->face) {
        int32_t pos[3];
        for (int c = 0; c < 3; ++c) pos[c] = rd(hunter + 12 + 4 * (uint32_t)c);
        psx_mod_write_byte(hunter + 0x46, r->face);
        fracture_place(hunter, pos);
    }
}

/* What someone else finished: the Alchemist has nothing more to ask, the rock
 * is gone and Hunter waits to talk, without the zap at 0x80078D20. */
static void fracture_story_tick(void) {
    const uint32_t alchemist = fracture_moby(FR_ALCHEMIST), hunter = fracture_moby(FR_HUNTER), rock = fracture_moby(FR_ROCK);
    const uint8_t facts = fracture.room.facts, h = psx_mod_read_byte(hunter + 0x48);
    if (facts & FR_ESCORT) {
        const uint32_t ai = psx_mod_read_word(hunter);
        const int thanked = (facts & FR_THANKED) && (psx_mod_read_byte(W_FRACTURE_ORBS) & 4);
        psx_mod_write_byte(W_FRACTURE_FLAGS, psx_mod_read_byte(W_FRACTURE_FLAGS) | 4);
        if (!psx_mod_read_byte(alchemist + 0x48) && !psx_mod_read_byte(alchemist + 0x49)) psx_mod_write_byte(alchemist + 0x49, 0xFA);
        if (!psx_mod_read_byte(rock + 0x48)) psx_mod_write_byte(rock + 0x48, 1);
        if (h == 0 || h == 5) {
            psx_mod_write_byte(hunter + 0x49, facts & FR_BASHED ? 0xFF : 1);
            /* The line that thanks us and gives the orb, as at 0x80078C98. */
            if (in_ram(ai) && !(facts & FR_BASHED)) psx_mod_write_byte(ai + 5, 2);
            fracture_animate(hunter, 1);
            psx_mod_write_byte(hunter + 0x48, 1);
        } else if ((facts & FR_BASHED) && (h == 1 || h == 4) && psx_mod_read_byte(hunter + 0x49) == 5)
            psx_mod_write_byte(hunter + 0x49, 0xFF); /* a death before the next checkpoint */
        /* He already thanked someone: he offers us the challenge too, as at
         * 0x80078A74. Line 0, the one of a copy just released, is his plea from
         * before the escort, and line 2 the thanks. */
        const uint8_t now = psx_mod_read_byte(hunter + 0x48), now2 = psx_mod_read_byte(hunter + 0x49);
        if (thanked && !(facts & FR_BASHED) && in_ram(ai) && (now == 1 || now == 4) && now2 == 1) {
            psx_mod_write_byte(W_FRACTURE_GIVEN, psx_mod_read_byte(W_FRACTURE_GIVEN) | 4);
            const uint8_t line = psx_mod_read_byte(ai + 2);
            if (line == 0 || line == 2) {
                psx_mod_write_byte(ai + 2, psx_mod_read_byte(W_HEADBASH) ? 7 : 6);
                psx_mod_write_byte(ai + 5, 1);
            }
        }
        fracture_face_tick(hunter);
        /* Whoever won left before Hunter thanked them: he thanks us, as at 0x80078FE8. */
        if ((facts & FR_BASHED) && !fracture.bashed_at) fracture.bashed_at = g_frame;
        int alone = 1;
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (fracture_here(slot)) alone = 0;
        if ((facts & FR_BASHED) && (alone || g_frame - fracture.bashed_at > 600) &&
            !(psx_mod_read_byte(W_FRACTURE_ORBS) & 1) && fracture_leader(FR_LEAD_HUNTER) < 0 &&
            psx_mod_read_byte(hunter + 0x48) == 1 && psx_mod_read_byte(hunter + 0x49) == 0xFF && in_ram(ai)) {
            psx_mod_write_byte(ai + 5, 2);
            psx_mod_write_byte(hunter + 0x49, 0xC8);
        }
    }
    const int leader = fracture_leader(FR_LEAD_FIGHT);
    for (int k = 0; k < FR_EARTHS; ++k) {
        const uint8_t bit = (uint8_t)(1u << k);
        if (facts & FR_BASHED) {
            fracture_hide(k);
            mark_collected(FR_EARTH + k);
            continue;
        }
        if (leader >= 0) continue;
        /* Nobody is fighting: one that a powerup killed is gone for everyone. */
        int gone = 0;
        for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
            if (fracture_here(slot) && (fracture.peer[slot].gone & bit)) gone = 1;
        if (gone) fracture_hide(k);
        else if (fracture.hidden & bit) fracture_rest(k);
    }
}

/* A partner hit their copy of an Earthshaper we lead. */
static void fracture_hits_tick(void) {
    const int mine = fracture_leader(FR_LEAD_FIGHT) == spyro_mp_net_my_slot();
    /* The scene of a defeat waits for the attacker's own animation: a shove
     * then would leave the Alchemist and the camera there for ever. */
    const uint8_t a = fracture_byte(FR_ALCHEMIST, 0x48);
    const int scene = (a && a != 3 && a != 0x21) || fracture_byte(FR_HUNTER, 0x48) == 0x63;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!fracture_here(slot)) { fracture.known[slot] = 0; continue; }
        const FractureRoom* p = &fracture.peer[slot];
        for (int k = 0; k < FR_EARTHS; ++k) {
            const uint32_t m = fracture_moby(FR_EARTH + k), ai = psx_mod_read_word(m);
            const int shove = fracture.known[slot] && fracture.shoves[slot][k] != p->shoves[k];
            const int bash = fracture.known[slot] && fracture.bashes[slot][k] != p->bashes[k];
            fracture.shoves[slot][k] = p->shoves[k];
            fracture.bashes[slot][k] = p->bashes[k];
            if (!mine || gone_byte(m) || !in_ram(ai)) continue;
            const uint8_t state = psx_mod_read_byte(m + 0x48);
            if (bash && state == 0xA) {
                psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x80000u);
                int left = 0;
                for (int o = 0; o < FR_EARTHS; ++o) left += o != k && !gone_byte(fracture_moby(FR_EARTH + o));
                fracture.heir = left ? 0 : (uint8_t)(slot + 1);
            }
            /* As at 0x80076E48, with the direction the partner charged in. */
            if (shove && !scene && !(state >= 7 && state <= 0xD) && state != 0x5E && state < 0x62) {
                psx_mod_write_word(ai, 0xF0);
                psx_mod_write_word(ai + 0x10, p->angle[k]);
                psx_mod_write_word(ai + 0x14, 0xC0);
                psx_mod_write_word(ai + 0x18, 0);
                psx_mod_write_word(ai + 0x20, 1);
                psx_mod_write_word(m + 0x18, 0);
                fracture_animate(m, 7);
                psx_mod_write_byte(m + 0x48, 7);
            }
        }
        fracture.known[slot] = 1;
    }
}

/* 0xCA: Hunter has reached the end of his path. With no Earthshaper left he
 * zaps us in front of him and thanks us (0x80078F30). A partner bashed the last
 * one: that is theirs. He holds until it has finished falling, since the zap
 * comes on the same update that removes it. */
static void fracture_abdicate(void) {
    const uint32_t hunter = fracture_moby(FR_HUNTER);
    const uint8_t stage = psx_mod_read_byte(hunter + 0x49);
    if (!fracture.heir || psx_mod_read_byte(hunter + 0x48) != 1 || (stage != 0xCA && stage != FR_HELD)) return;
    const int slot = fracture.heir - 1;
    int left = 0;
    for (int k = 0; k < FR_EARTHS; ++k) left += !gone_byte(fracture_moby(FR_EARTH + k));
    if (left && fracture_here(slot)) {
        psx_mod_write_byte(hunter + 0x49, FR_HELD);
        return;
    }
    fracture.heir = 0;
    if (!fracture_here(slot)) {
        psx_mod_write_byte(hunter + 0x49, 0xCA);
        return;
    }
    FractureRoom* r = &fracture.room;
    r->crown = (uint8_t)((r->crown + 0x10) & 0xF0) | (uint8_t)slot;
    r->facts |= FR_BASHED;
    r->leads &= (uint8_t)~((1u << FR_LEAD_HUNTER) | (1u << FR_LEAD_FIGHT));
    psx_mod_write_byte(hunter + 0x49, 0xFF);
    fracture.dirty = 1;
}

/* The other side of it. `followed`: we were in that round, not just arriving. */
static void fracture_crown_tick(int followed) {
    const uint32_t hunter = fracture_moby(FR_HUNTER);
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!fracture_here(slot)) continue;
        const FractureRoom* p = &fracture.peer[slot];
        if (p->crown == fracture.crowned[slot]) continue;
        fracture.crowned[slot] = p->crown;
        if (!followed || (p->crown & 15) != spyro_mp_net_my_slot()) continue;
        for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(hunter + 0x44 + b, p->pose[FR_K_HUNTER].turn[b]);
        fracture_place(hunter, p->pose[FR_K_HUNTER].pos);
        psx_mod_write_byte(W_FRACTURE_GIVEN, psx_mod_read_byte(W_FRACTURE_GIVEN) | 4);
        psx_mod_write_byte(hunter + 0x48, 1);
        psx_mod_write_byte(hunter + 0x49, 0xCA);
    }
}

/* Go on with the round of a partner who died or left, from where it was. */
static void fracture_adopt(int g, const FractureRoom* p) {
    FractureRoom* r = &fracture.room;
    const uint32_t alchemist = fracture_moby(FR_ALCHEMIST), hunter = fracture_moby(FR_HUNTER);
    const uint32_t am = psx_mod_read_word(alchemist), hm = psx_mod_read_word(hunter);
    const int walk = g == FR_LEAD_ALCHEMIST, who = walk ? FR_K_ALCHEMIST : FR_K_HUNTER;
    const uint32_t m = walk ? alchemist : hunter, ai = walk ? am : hm, route = fracture_route(who);
    if (!fracture.kept || !in_ram(am) || !in_ram(hm) || !in_ram(route)) return;
    for (int k = 0; k < FR_EARTHS; ++k) {
        const uint32_t e = fracture_moby(FR_EARTH + k), mind = psx_mod_read_word(e);
        const uint8_t state = p->pose[k].state;
        if ((p->gone & (1u << k)) || state == 0x62 || state >= 0xFDu) {
            fracture_hide(k);
            fracture.hidden &= (uint8_t)~(1u << k); /* ours now: we tell the others */
            continue;
        }
        fracture_rest(k);
        if (!in_ram(mind)) continue;
        for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(e + 0x44 + b, p->pose[k].turn[b]);
        psx_mod_write_byte(e + 0x52, p->pose[k].zone);
        fracture_place(e, p->pose[k].pos);
        fracture.struck[k] = 0;
        if (!walk && (state == 9 || state == 0xA)) {
            /* Stunned. Its time starts again: the partner needs some to get here. */
            fracture_animate(e, 0xA);
            psx_mod_write_word(mind + 0x1C, 0xA0);
            psx_mod_write_byte(e + 0x49, 0);
            psx_mod_write_byte(e + 0x48, 0xA);
        } else {
            psx_mod_write_word(mind, 0xF0);
            psx_mod_write_word(mind + 0x20, 1); /* away from home, as at 0x80076DD0 */
            fracture_animate(e, 0);
            psx_mod_write_byte(e + 0x48, 0);
        }
    }
    fracture_rest(FR_K_HUNTER);
    if (walk) fracture_rest(FR_K_ALCHEMIST);
    fracture.puppet = 0;
    for (uint32_t b = 0; b < 3; ++b) psx_mod_write_byte(m + 0x44 + b, p->pose[who].turn[b]);
    psx_mod_write_byte(m + 0x52, p->pose[who].zone);
    fracture_place(m, p->pose[who].pos);
    psx_mod_write_word(m + 0x18, 0);
    psx_mod_write_byte(m + 0x4A, 0xFF);
    /* A defeat has to bring us back to the retry dialogue, as it would have
     * brought them: the checkpoint of 0x8007A294 and 0x80078AE0. */
    psx_mod_write_byte(m + 0x49, walk ? 3 : 4);
    psx_mod_write_byte(ai + 5, 1);
    call_native(0x8004C214u, m + 0x49, 1, W_FRACTURE_SAVE);
    if (walk) call_native(0x8004C214u, ai + 5, 1, W_FRACTURE_SAVE);
    const uint32_t spot = psx_mod_read_word(ai + (walk ? 0x2C : 0x5C));
    if (in_ram(spot)) call_native(0x8004C0C8u, 0x80067414u, spot + 0x0C, psx_mod_read_byte(W_SPYRO_ADDR + 0x0E));
    for (uint32_t b = 0; b < 12; ++b) psx_mod_write_byte(route + b, p->route[walk][b]);
    if (walk) {
        fracture_animate(m, 3);
        psx_mod_write_byte(m + 0x48, 3);
        r->leads = (1u << FR_LEAD_ALCHEMIST) | (1u << FR_LEAD_FIGHT);
    } else {
        const uint8_t state = p->pose[who].state;
        uint8_t stage = p->stage == FR_HELD ? 0xCA : p->stage;
        for (uint32_t b = 0; b < sizeof p->aim; ++b) psx_mod_write_byte(ai + 0x58 + b, p->aim[b]);
        psx_mod_write_byte(ai + 2, p->line[0]);
        if (state == 3) {
            /* The arrow in the air was theirs. If it had not arrived, shoot again. */
            const uint32_t target = psx_mod_read_word(ai + 0x58);
            const uint8_t was = in_ram(target) ? psx_mod_read_byte(target + 0x48) : 0xFF;
            stage = was == 0xA || was >= 0x80;
        } else if (state == 2) stage = 0;
        fracture_animate(m, state);
        psx_mod_write_byte(m + 0x49, stage);
        psx_mod_write_byte(m + 0x48, state);
        r->leads = (1u << FR_LEAD_HUNTER) | (1u << FR_LEAD_FIGHT);
    }
    fracture.renounced &= (uint8_t)~(1u << g);
    fracture.dirty = 1;
}

static void fracture_succeed(void) {
    const int me = spyro_mp_net_my_slot();
    int next = -1, from = -1;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) {
        if (!fracture_here(slot)) continue;
        const FractureRoom* p = &fracture.peer[slot];
        if (p->drops == fracture.dropped[slot]) continue;
        fracture.dropped[slot] = p->drops;
        if (p->next == me + 1) from = slot;
    }
    for (int g = 0; g < FR_LEAD_FIGHT; ++g) {
        const int old = fracture.follows[g] - 1;
        if (old < 0) continue;
        const int leader = fracture_leader(g);
        const FractureRoom* p = &fracture.peer[old];
        const int gone = !fracture_here(old) && leader < 0;
        fracture.follows[g] = leader >= 0 && leader != me ? (uint8_t)(leader + 1) : 0;
        if (leader >= 0 || !(fracture.puppet & (1u << g)) || psx_mod_read_word(W_STATE_ADDR)) continue;
        if (fracture_open_round(1u << g, p->pose[FR_K_ALCHEMIST].state, p->pose[FR_K_HUNTER].state, p->stage) != g) continue;
        const unsigned near = fracture.arena[g == FR_LEAD_ALCHEMIST];
        if (from == old || (gone && (near & (1u << me)) && !(near & ((1u << me) - 1)))) { next = g; from = old; break; }
    }
    if (next >= 0) fracture_adopt(next, &fracture.peer[from]);
    for (int g = 0; g < FR_LEADS; ++g) {
        const int leader = fracture_leader(g);
        if (leader >= 0 && leader != me) fracture.follows[g] = (uint8_t)(leader + 1);
    }
}

/* Our checkpoint still has the round a partner went on with. */
static void fracture_renounce(void) {
    const uint32_t alchemist = fracture_moby(FR_ALCHEMIST), hunter = fracture_moby(FR_HUNTER);
    const uint32_t ai = psx_mod_read_word(hunter);
    const uint8_t stage = psx_mod_read_byte(hunter + 0x49);
    if ((fracture.renounced & (1u << FR_LEAD_ALCHEMIST)) && psx_mod_read_byte(alchemist + 0x49) == 3 &&
        psx_mod_read_byte(alchemist + 0x48) < 2) {
        fracture_animate(alchemist, 0);
        psx_mod_write_byte(alchemist + 0x48, 0);
        psx_mod_write_byte(alchemist + 0x49, 0);
    }
    if ((fracture.renounced & (1u << FR_LEAD_HUNTER)) && psx_mod_read_byte(hunter + 0x48) < 2 && (stage == 4 || stage == 5) && in_ram(ai)) {
        psx_mod_write_byte(hunter + 0x49, 1);
        psx_mod_write_byte(ai + 2, rd16(W_HEADBASH) ? 7 : 6);
    }
}

/* The retry dialogue opens on the first update after the load, before our
 * tick can take the round out of the actors. */
static int fracture_talk_blocked(uint32_t npc) {
    const uint8_t state = psx_mod_read_byte(npc + 0x48), stage = psx_mod_read_byte(npc + 0x49);
    if (npc == fracture_moby(FR_ALCHEMIST)) return (fracture.renounced & (1u << FR_LEAD_ALCHEMIST)) && !state && stage == 3;
    return npc == fracture_moby(FR_HUNTER) && (fracture.renounced & (1u << FR_LEAD_HUNTER)) && state == 1 && stage == 5;
}

/* Who could go on with each round: beside the Alchemist, or for the bashes
 * beside Hunter or any Earthshaper still standing, as they are far apart. */
static void fracture_arena(const Player* me, const SpyroMpPeer* peers, int n) {
    fracture.arena[0] = fracture.arena[1] = 0;
    for (int i = -1; i < n; ++i) {
        if (i < 0 ? psx_mod_read_word(W_STATE_ADDR) == 3 : peers[i].cur.level != W_FRACTURE || peers[i].cur.game_state == 3) continue;
        const uint16_t bit = (uint16_t)(1u << (i < 0 ? me->slot : peers[i].slot));
        int32_t at[2];
        for (uint32_t c = 0; c < 2; ++c) {
            at[c] = rd(W_SPYRO_ADDR + 4 * c);
            if (i >= 0) memcpy(&at[c], peers[i].cur.block + 4 * c, 4);
        }
        for (int k = 0; k < FR_ACTORS; ++k) {
            const uint32_t m = fracture_moby(fracture_actor(k));
            if (k < FR_EARTHS && ((fracture.room.gone | fracture.hidden) & (1u << k) || psx_mod_read_byte(m + 0x48) >= 0x80)) continue;
            const int64_t dx = (int64_t)at[0] - rd(m + 12), dy = (int64_t)at[1] - rd(m + 16);
            if (dx * dx + dy * dy <= 16000LL * 16000) fracture.arena[k == FR_K_ALCHEMIST] |= bit;
        }
    }
}

static void fracture_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    const unsigned mine = 1u << me->slot;
    fracture.present = mine;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_FRACTURE) fracture.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(fracture.present & (1u << slot))) fracture.heard[slot] = 0;
    if (fracture.present != mine) fracture.shared = 1;
    if (fracture.reload || fracture.base != g_base || tick < fracture.tick) {
        /* A new load of the actors. What the room did stays for the visit.
         * A player who was always alone gets the native checkpoint. */
        fracture.reload = fracture.loaded = fracture.puppet = fracture.kept = 0;
        fracture.hidden = fracture.opened = 0;
        memset(fracture.struck, 0, sizeof fracture.struck);
        fracture.led = fracture.heir = fracture.left = 0;
        memset(fracture.follows, 0, sizeof fracture.follows);
        fracture.base = g_base;
        fracture.room.leads = fracture.room.gone = 0;
        if (!fracture.shared) memset(&fracture.room, 0, sizeof fracture.room);
    }
    fracture.tick = tick;
    if (tick < 5) return;
    if (!fracture.loaded) {
        fracture_renounce();
        fracture_keep();
    }
    fracture_arena(me, peers, n);
    if (tick > 60 || fracture.room.leads) fracture.room.resume = 0;
    fracture_sample();
    fracture_satyr_tick();
    const int followed = (fracture.puppet & (1u << FR_LEAD_HUNTER)) != 0;
    fracture_abdicate();
    fracture_succeed();
    for (int g = 0; g < FR_LEADS; ++g) fracture_puppet_tick(g);
    fracture_story_tick();
    fracture_crown_tick(followed);
    fracture_hits_tick();
    fracture.loaded = 1;
    if (n && (fracture.dirty || g_frame % (fracture.room.leads ? 2 : 20) == 0)) fracture_send();
}

/* The temple's layers, opened by the freed satyrs. */
static int fracture_local_anim(uint32_t id) { return id <= 6; }

static void fracture_on_reload(void) {
    fracture_yield();
    fracture_reload();
}

static int fracture_talk_check(CPUState* cpu) {
    if (!fracture_active() || !fracture_talk_blocked(cpu->a0)) return 0;
    cpu->v0 = 0;
    return 1;
}

static int fracture_awarded(void) { return psx_mod_read_byte(W_FRACTURE_ORBS); }

static void fracture_reset(void) { memset(&fracture, 0, sizeof fracture); }

static void fracture_leave(unsigned why) {
    (void)why;
    fracture_reset();
}

static void fracture_paused(uint32_t state) {
    if (state == 1 || state == 4) fracture_idle_send();
}

static int fracture_on_receive(const Packet* p) {
    if (!room_packet(p, W_FRACTURE, sizeof(FractureRoom))) return 0;
    if (fracture_active()) fracture_receive(p->msg, p->from);
    return 1;
}

static void fracture_on_tick(const Tick* t) {
    if (fracture_active()) fracture_tick(t->me, t->peers, t->n_peers);
}

const LevelModule fracture_level = {
    .id = W_FRACTURE,
    .reset = fracture_reset,
    .leave = fracture_leave,
    .paused = fracture_paused,
    .receive = fracture_on_receive,
    .tick = fracture_on_tick,
    .awarded = fracture_awarded,
    .reload = fracture_on_reload,
    .local_actor = fracture_local,
    .local_anim = fracture_local_anim,
    .anim_started = fracture_note_anim,
    .on_talk_check = fracture_talk_check,
};
