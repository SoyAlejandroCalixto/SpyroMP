/* Mystic Marsh. Basil, the professor and the animals that trade lock, film or
 * zap the local Spyro, and an item carried in the mouth follows him, so they all
 * run locally. This message carries what they share: the thieves caught, where
 * each item is and which trades were made. One player has each item; only that
 * client's animals and professor see it arrive. The others get a copy. */
#include "levels.h"

#define W_MARSH_BRUTE 0x1F2u  /* Mystic Marsh; +0x49 = 2 while it squashes Spyro */

enum { MM_THIEVES = 4, MM_ITEMS = 6, MM_TRADERS = 6, MM_BIRD = 1, MM_BASIL = 40, MM_PROFESSOR = 63 };
enum { MM_WON_JETS = 1, MM_WON_THIEVES = 2, MM_WON_PENCIL = 4, MM_HUNT = 8 }; /* the first three as in the level's flags */
enum { MM_LAST_THIEF = 1 };
#define W_MARSH_ORBS   (W_LEVEL_ORBS + 22)
#define W_MARSH_COUNT  0x80066FECu /* thieves caught */
#define W_MARSH_HUNT   0x8006ABF8u /* Basil asked for them */
#define W_MARSH_HUD    0x80066F30u
#define W_SPYRO_MOUTH  0x8006A15Cu /* the moby Spyro carries */
#define MM_PLUG        0x273u

typedef struct {
    int32_t pos[3];
    uint8_t turn[4];
    uint8_t seq, by;               /* times it changed hands; slot + 1 of who has it */
    uint8_t state, shown;          /* moby +0x48 and +0x4C */
} MarshItem;

typedef struct {
    int32_t pos[3];
    uint8_t turn[4], anim[5];
    uint8_t phase, by;             /* 0 waiting, 1 trading, 2 done; slot + 1 of who trades */
    uint8_t spare;
} MarshTrader;

typedef struct {
    uint8_t tag, level;
    uint8_t facts, leads;
    uint8_t caught, spare[3];
    MarshItem item[MM_ITEMS];
    MarshTrader trader[MM_TRADERS];
} MarshRoom;

static struct {
    MarshRoom room, peer[SPYRO_MP_MAX_PLAYERS];
    unsigned heard[SPYRO_MP_MAX_PLAYERS];
    uint32_t base, tick;
    unsigned present;
    uint8_t loaded, reload, dirty, shared;
    uint8_t fled[MM_THIEVES];      /* state on the last tick */
    unsigned hit[MM_THIEVES], struck, thieves_since;
    uint8_t last[MM_ITEMS];        /* state on the last tick, ours or written by us */
    uint8_t still[MM_ITEMS];
    int32_t rest[MM_ITEMS][3];     /* where the level leaves it */
    unsigned orphan[MM_ITEMS], widow[MM_TRADERS];
} marsh;

static const uint8_t marsh_thief[MM_THIEVES] = {29, 39, 43, 49};
static const uint8_t marsh_item[MM_ITEMS] = {55, 56, 57, 58, 59, 61};
/* Each animal, the item it wants (its AI holds the index at `link`), the item
 * it gives and the state it ends in. The bird flies the second item over. */
static const struct { uint8_t moby, link, wants, gives, end; } marsh_deal[MM_TRADERS] = {
    {50, 0, 0, 1, 3}, {62, 0xFF, 0, 1, 0xFD}, {51, 0, 1, 2, 4}, {52, 0x14, 2, 3, 3}, {54, 0, 3, 4, 4}, {60, 0, 4, 5, 3},
};

static uint32_t marsh_moby(int i) { return g_base + (uint32_t)i * W_MOBY; }

static uint32_t marsh_ai(int i) { return psx_mod_read_word(marsh_moby(i)); }

static int marsh_active(void) {
    return g_base && g_level == W_MARSH && g_count == 238 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_MARSH && spyro_mp_net_my_slot() >= 0;
}

static int marsh_local(int i, uint32_t type) {
    if (type == 0x15 || type == 0x1FE || type == 0x25C || i == 53) return 1;
    for (int k = 0; k < MM_TRADERS; ++k) if (marsh_deal[k].moby == i) return 1;
    return 0;
}

static int marsh_here(int slot) {
    return slot >= 0 && slot != spyro_mp_net_my_slot() && (marsh.present & (1u << slot)) && marsh.heard[slot] &&
           g_frame - marsh.heard[slot] < 360;
}

static int marsh_company(void) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot) if (marsh_here(slot)) return 1;
    return 0;
}

static int marsh_other(uint8_t bit) {
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (marsh_here(slot) && (marsh.peer[slot].leads & bit)) return slot;
    return -1;
}

/* No snapshots of a thief that was caught or has a hit pending (+0x18): the
 * copy would take that hit as its own. */
static int marsh_held(int i) {
    if (!marsh_active() || marsh.base != g_base) return 0;
    for (int j = 0; j < MM_THIEVES; ++j)
        if (marsh_thief[j] == i) return ((marsh.room.caught >> j) & 1) || psx_mod_read_byte(marsh_moby(i) + 0x48) >= 7 ||
                                             psx_mod_read_word(marsh_moby(i) + 0x18);
    return 0;
}

/* ---- thieves ---- */

/* 7, 8 and 9: hit. A plug then flies around the local Spyro and counts one. */
static void marsh_thieves_sample(void) {
    MarshRoom* r = &marsh.room;
    if (psx_mod_read_byte(W_MARSH_HUNT)) r->facts |= MM_HUNT;
    for (int j = 0; j < MM_THIEVES; ++j) {
        const uint32_t m = marsh_moby(marsh_thief[j]);
        const uint8_t bit = (uint8_t)(1u << j), state = psx_mod_read_byte(m + 0x48);
        const int down = state >= 7 && state <= 9, was = marsh.fled[j] >= 7 && marsh.fled[j] <= 9;
        if (gone_byte(m)) { if (!(r->caught & bit)) { r->caught |= bit; marsh.dirty = 1; } }
        else if (down && !was && !(r->caught & bit)) {
            r->caught |= bit;
            marsh.dirty = 1;
            marsh.struck = g_frame ? g_frame : 1;
            if (r->caught == 15) r->leads |= MM_LAST_THIEF;
        }
        marsh.fled[j] = state;
    }
    if (r->facts & MM_WON_THIEVES) r->leads &= (uint8_t)~MM_LAST_THIEF;
}

static unsigned marsh_plugs(void) {
    const uint32_t end = psx_mod_read_word(W_SPAWN_LIMIT);
    unsigned n = 0;
    for (uint32_t m = psx_mod_read_word(W_ARRAY_END); in_ram(m) && m < end; m += W_MOBY) {
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (state == 0xFF) break;
        if (state < 0xFD && moby_type(m) == MM_PLUG) ++n;
    }
    return n;
}

static void marsh_thieves_tick(void) {
    MarshRoom* r = &marsh.room;
    const uint32_t basil = marsh_moby(MM_BASIL), ai = marsh_ai(MM_BASIL);
    unsigned caught = 0;
    int dying = 0;
    for (int j = 0; j < MM_THIEVES; ++j) {
        const int i = marsh_thief[j];
        const uint32_t m = marsh_moby(i);
        const uint8_t bit = (uint8_t)(1u << j), state = psx_mod_read_byte(m + 0x48);
        if (!(r->caught & bit)) continue;
        ++caught;
        if (gone_byte(m)) { marsh.hit[j] = 0; continue; }
        if (state >= 7 && state <= 9 && !marsh.hit[j]) { ++dying; continue; } /* ours */
        /* Someone else's: it flies off, without the plug. */
        if (!marsh.hit[j]) marsh.hit[j] = g_frame ? g_frame : 1;
        if (!marsh.loaded || g_frame - marsh.hit[j] > 150) { moby_hide(i); continue; }
        if (state == 8 || state == 9) psx_mod_write_byte(m + 0x48, W_STATE_COPY);
        else if (state < 7) {
            if (!psx_mod_read_byte(m + 0x51)) psx_mod_write_byte(m + 0x51, 0x80);
            psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
        }
        marsh.fled[j] = 7;
    }
    if (!in_ram(ai)) return;
    if ((r->facts & MM_HUNT) && !psx_mod_read_byte(W_MARSH_HUNT)) {
        psx_mod_write_byte(W_MARSH_HUNT, 1);
        call_native(0x8004C214u, W_MARSH_HUNT, 1, 0x8006718Cu);
        if (!(r->facts & MM_WON_THIEVES)) {
            psx_mod_write_word(W_MARSH_HUD, 1);
            call_native(0x8004C214u, W_MARSH_HUD, 4, 0x8006718Cu);
        }
        if (psx_mod_read_byte(ai + 2) == 0) psx_mod_write_byte(ai + 2, 1);
    }
    /* Our plugs still in the air add theirs when they land (0x80080E44). */
    unsigned count = caught - (unsigned)dying, plugs = marsh_plugs();
    count = count > plugs ? count - plugs : 0;
    if (r->caught == 15 && !(r->facts & MM_WON_THIEVES)) {
        const int me = spyro_mp_net_my_slot(), other = marsh_other(MM_LAST_THIEF);
        if (r->leads & MM_LAST_THIEF) {
            if (other >= 0 && other < me) { r->leads &= (uint8_t)~MM_LAST_THIEF; marsh.dirty = 1; }
        } else if (other >= 0) marsh.thieves_since = 0;
        else {
            /* Two last hits at once, or their player left. A recent one sees
             * the scene. Otherwise the orb waits for whoever talks to Basil. */
            if (!marsh.thieves_since) marsh.thieves_since = g_frame ? g_frame : 1;
            const unsigned age = g_frame - marsh.thieves_since;
            if (marsh.struck && g_frame - marsh.struck < 240 && age > 20u + 15u * (unsigned)me) {
                r->leads |= MM_LAST_THIEF;
                marsh.dirty = 1;
            } else if (age > 400) {
                r->facts |= MM_WON_THIEVES;
                marsh.dirty = 1;
            }
        }
        /* 4 brings Basil's scene (0x8007FB80). */
        if (!(r->leads & MM_LAST_THIEF) && count > 3) count = 3;
    }
    if ((r->facts & MM_WON_THIEVES) && !(psx_mod_read_byte(W_LEVEL_FLAGS) & MM_WON_THIEVES) &&
        !psx_mod_read_byte(basil + 0x48)) {
        psx_mod_write_byte(W_LEVEL_FLAGS, psx_mod_read_byte(W_LEVEL_FLAGS) | MM_WON_THIEVES);
        psx_mod_write_byte(ai + 5, 0);
    }
    psx_mod_write_word(W_MARSH_COUNT, count);
}

/* ---- items ---- */

static int marsh_flying(uint8_t state) { return state == 1 || state == 2 || state == 3 || state == 6; }

static void marsh_item_note(int k, uint8_t state) {
    MarshItem* t = &marsh.room.item[k];
    const uint32_t m = marsh_moby(marsh_item[k]);
    if (t->state != state) marsh.dirty = 1;
    t->state = state;
    t->shown = psx_mod_read_byte(m + 0x4C);
    for (uint32_t c = 0; c < 3; ++c) t->pos[c] = rd(m + 12 + 4 * c);
    for (uint32_t b = 0; b < 4; ++b) t->turn[b] = psx_mod_read_byte(m + 0x44 + b);
}

static void marsh_item_take(int k) {
    MarshItem* t = &marsh.room.item[k];
    ++t->seq;
    if (!t->seq) t->seq = 1;
    t->by = (uint8_t)(spyro_mp_net_my_slot() + 1);
    marsh.dirty = 1;
}

/* It goes back to where the level leaves it, for anyone to pick up. */
static void marsh_item_return(int k) {
    MarshItem* t = &marsh.room.item[k];
    marsh_item_take(k);
    t->state = 0;
    t->shown = 0x20;
    memcpy(t->pos, marsh.rest[k], sizeof t->pos);
}

static void marsh_items_sample(void) {
    const int mine = spyro_mp_net_my_slot() + 1;
    for (int k = 0; k < MM_ITEMS; ++k) {
        const uint32_t m = marsh_moby(marsh_item[k]), ai = marsh_ai(marsh_item[k]);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        MarshItem* t = &marsh.room.item[k];
        if (gone_byte(m) || state == W_STATE_COPY || !in_ram(ai)) continue;
        if (!marsh.loaded) {
            for (uint32_t c = 0; c < 3; ++c) marsh.rest[k][c] = rd(ai + 0x10 + 4 * c);
            marsh.last[k] = state;
            continue;
        }
        if (state != marsh.last[k] && t->by != mine) marsh_item_take(k); /* picked up, thrown to us or given */
        marsh.last[k] = state;
        if (t->by != mine) continue;
        /* It waits a moment on the ground: our animals look at it first. */
        if (state) marsh.still[k] = 0;
        else if (marsh.still[k] < 30) ++marsh.still[k];
        marsh_item_note(k, !state && marsh.still[k] < 20 && t->state ? 3 : state);
    }
}

static int marsh_deal_done(int item) {
    for (int k = 0; k < MM_TRADERS; ++k)
        if (marsh_deal[k].wants == item && marsh_deal[k].link != 0xFF) return marsh.room.trader[k].phase == 2;
    return 0;
}

static void marsh_items_tick(void) {
    const int me = spyro_mp_net_my_slot();
    for (int k = 0; k < MM_ITEMS; ++k) {
        const uint32_t m = marsh_moby(marsh_item[k]);
        MarshItem* t = &marsh.room.item[k];
        if (!t->seq || gone_byte(m)) continue;
        if (t->by == me + 1 && marsh.loaded) continue;
        if (t->by != me + 1 && marsh_flying(t->state) && !marsh_here(t->by - 1)) {
            if (!marsh.orphan[k]) marsh.orphan[k] = g_frame ? g_frame : 1;
            if (g_frame - marsh.orphan[k] > 60u + 30u * (unsigned)me) marsh_item_return(k);
        } else marsh.orphan[k] = 0;
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        const uint8_t want = marsh_flying(t->state) ? (uint8_t)W_STATE_COPY : t->state;
        if (state == 1 && want != 1 && psx_mod_read_word(W_SPYRO_MOUTH) == m) psx_mod_write_word(W_SPYRO_MOUTH, 0);
        if (state != want) {
            psx_mod_write_byte(m + 0x48, want);
            psx_mod_write_byte(m + 0x49, 0);
            psx_mod_write_byte(m + 0x4C, t->state == 1 ? 0 : t->shown);
            if (t->state == 1 || !t->shown) psx_mod_write_byte(m + 0x4D, 0);
        }
        if (want == W_STATE_COPY) {
            psx_mod_write_byte(m + 0x4A, 0xFF);
            psx_mod_write_byte(m + 0x4C, t->state == 1 ? 0 : 0x20);
        }
        marsh.last[k] = want;
        /* Traded away, it follows the animal that has it (0x8007C910). */
        if (t->state == 4 || (t->state == 5 && marsh_deal_done(k))) continue;
        uint32_t word;
        int64_t far = 0;
        for (uint32_t c = 0; c < 3; ++c) {
            const int64_t d = (int64_t)t->pos[c] - rd(m + 12 + 4 * c);
            far += d * d;
        }
        memcpy(&word, t->turn, 4);
        if (far > 16 * 16) moby_place(m, (const uint32_t*)t->pos, (word & 0xFFFFFFu) | (psx_mod_read_word(m + 0x44) & 0xFF000000u));
    }
}

/* ---- trades ---- */

static void marsh_traders_sample(void) {
    const int mine = spyro_mp_net_my_slot() + 1;
    for (int k = 0; k < MM_TRADERS; ++k) {
        const uint32_t m = marsh_moby(marsh_deal[k].moby);
        MarshTrader* t = &marsh.room.trader[k];
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (t->phase == 2 || state == W_STATE_COPY) continue;
        if (!t->phase) {
            if (!state) continue;
            t->phase = 1;
            t->by = (uint8_t)mine;
            marsh.dirty = 1;
        }
        if (t->by != mine) continue;
        if (!gone_byte(m)) {
            for (uint32_t c = 0; c < 3; ++c) t->pos[c] = rd(m + 12 + 4 * c);
            for (uint32_t b = 0; b < 4; ++b) t->turn[b] = psx_mod_read_byte(m + 0x44 + b);
            for (uint32_t b = 0; b < 5; ++b) t->anim[b] = psx_mod_read_byte(m + 0x3C + b);
        }
        if (state == marsh_deal[k].end || gone_byte(m)) {
            /* The bird waves this through at once: it leaves when it is done. */
            t->phase = 2;
            marsh.dirty = 1;
        }
    }
}

static void marsh_link(int k, int real) {
    const uint32_t ai = marsh_ai(marsh_deal[k].moby);
    if (marsh_deal[k].link == 0xFF || !in_ram(ai)) return;
    psx_mod_write_word(ai + marsh_deal[k].link, real ? marsh_item[marsh_deal[k].wants] : MM_BASIL);
}

/* The trade is over: the next item is out and the animal keeps ours. */
static void marsh_deal_end(int k) {
    MarshTrader* t = &marsh.room.trader[k];
    const int next = marsh_deal[k].gives;
    t->phase = 2;
    t->anim[1] = 0;
    marsh.dirty = 1;
    if (!marsh.room.item[next].seq || marsh_flying(marsh.room.item[next].state) || marsh.room.item[next].state == 4)
        marsh_item_return(next);
}

static void marsh_traders_tick(void) {
    const int me = spyro_mp_net_my_slot(), company = marsh_company();
    for (int k = 0; k < MM_TRADERS; ++k) {
        const int i = marsh_deal[k].moby;
        const uint32_t m = marsh_moby(i);
        MarshTrader* t = &marsh.room.trader[k];
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        const int bird = k == MM_BIRD;
        if (gone_byte(m)) continue;
        if (!t->phase) {
            const MarshItem* w = &marsh.room.item[marsh_deal[k].wants];
            marsh_link(k, !w->seq || w->by == me + 1);
            continue;
        }
        if (t->phase == 1 && t->by == me + 1) {
            marsh_link(k, 1);
            continue;
        }
        if (t->phase == 1 && !marsh_here(t->by - 1)) {
            if (!marsh.widow[k]) marsh.widow[k] = g_frame ? g_frame : 1;
            if (g_frame - marsh.widow[k] > 60u + 30u * (unsigned)me || !company) marsh_deal_end(k);
        } else marsh.widow[k] = 0;
        if (t->phase == 2) {
            if (bird) { moby_hide(i); continue; }
            if (state == marsh_deal[k].end) continue;
            if (state && state != W_STATE_COPY) continue;     /* our own scene is still running */
            marsh_link(k, 1);
            psx_mod_write_byte(m + 0x49, 2);              /* it already threw the next one */
            psx_mod_write_byte(m + 0x48, marsh_deal[k].end);
        } else {
            psx_mod_write_byte(m + 0x48, W_STATE_COPY);
            psx_mod_write_byte(m + 0x4A, 0xFF);
            if (bird) psx_mod_write_byte(m + 0x4C, 0x20);
        }
        moby_anim(m, t->anim[1]);
        moby_glide(m, t->pos, t->turn);
    }
}

/* ---- the professor ---- */

static void marsh_professor_tick(void) {
    const uint32_t m = marsh_moby(MM_PROFESSOR), ai = marsh_ai(MM_PROFESSOR);
    const MarshItem* first = &marsh.room.item[0];
    if (!in_ram(ai)) return;
    const uint8_t state = psx_mod_read_byte(m + 0x48);
    /* Someone already has the first item out: he does not throw it again. */
    if (first->seq && first->by != spyro_mp_net_my_slot() + 1 && !psx_mod_read_word(ai + 0x3C) && state != 3) {
        psx_mod_write_word(ai + 0x3C, 1);
        if (state == 1 && !psx_mod_read_byte(m + 0x49)) {
            psx_mod_write_byte(m + 0x48, 0);
            moby_anim(m, 0);
        }
    }
    if ((marsh.room.facts & MM_WON_PENCIL) && !(psx_mod_read_byte(W_LEVEL_FLAGS) & MM_WON_PENCIL) && !state) {
        psx_mod_write_byte(W_LEVEL_FLAGS, psx_mod_read_byte(W_LEVEL_FLAGS) | MM_WON_PENCIL);
        psx_mod_write_byte(ai + 2, 6);
        psx_mod_write_byte(ai + 5, 0);
    }
}

/* ---- results ---- */

/* An orb someone else won: our NPC moves on to its next line. */
static void marsh_orbs_tick(void) {
    const uint8_t orbs = psx_mod_read_byte(W_MARSH_ORBS), given = psx_mod_read_byte(W_LEVEL_FLAGS_GIVEN);
    const uint8_t next = orbs & (uint8_t)~given, flags = psx_mod_read_byte(W_LEVEL_FLAGS);
    const uint32_t basil = marsh_ai(MM_BASIL), prof = marsh_ai(MM_PROFESSOR);
    uint8_t done = next & MM_WON_JETS;               /* the jets run with the flag (0x8008159C) */
    if ((next & flags & MM_WON_THIEVES) && in_ram(basil) && !psx_mod_read_byte(marsh_moby(MM_BASIL) + 0x48) &&
        psx_mod_read_byte(basil + 5) != 2) {
        psx_mod_write_byte(basil + 2, 3);
        psx_mod_write_byte(basil + 5, 0);
        done |= MM_WON_THIEVES;
    }
    if ((next & flags & MM_WON_PENCIL) && in_ram(prof) && !psx_mod_read_byte(marsh_moby(MM_PROFESSOR) + 0x48) &&
        psx_mod_read_byte(prof + 5) != 2) {
        psx_mod_write_byte(prof + 2, 7);
        psx_mod_write_byte(prof + 5, 0);
        psx_mod_write_byte(marsh_moby(MM_PROFESSOR) + 0x48, 4);
        moby_anim(marsh_moby(MM_PROFESSOR), 4);
        done |= MM_WON_PENCIL;
    }
    if (!done) return;
    psx_mod_write_byte(W_LEVEL_FLAGS, flags | done);
    psx_mod_write_byte(W_LEVEL_FLAGS_GIVEN, given | done);
}

/* ---- network ---- */

static void marsh_sample(void) {
    const uint8_t facts = marsh.room.facts, leads = marsh.room.leads;
    marsh.room.facts |= psx_mod_read_byte(W_LEVEL_FLAGS) & (MM_WON_THIEVES | MM_WON_PENCIL);
    marsh_thieves_sample();
    marsh_items_sample();
    marsh_traders_sample();
    if (facts != marsh.room.facts || leads != marsh.room.leads) marsh.dirty = 1;
}

static void marsh_send(void) {
    marsh.room.tag = 'V';
    marsh.room.level = W_MARSH;
    if (spyro_mp_net_send_msg(&marsh.room, sizeof marsh.room)) marsh.dirty = 0;
}

static void marsh_idle_send(void) {
    if (!marsh_active() || !marsh.loaded || marsh.base != g_base) return;
    marsh_sample();
    if (marsh.dirty || g_frame % 15 == 0) marsh_send();
}

/* Whoever dies drops what they had. */
static void marsh_reload(void) {
    if (marsh.reload) return;
    marsh.reload = 1;
    MarshRoom* r = &marsh.room;
    const int mine = spyro_mp_net_my_slot() + 1;
    r->leads = 0;
    if (!r->tag) return;
    for (int k = 0; k < MM_TRADERS; ++k) if (r->trader[k].phase == 1 && r->trader[k].by == mine) marsh_deal_end(k);
    for (int k = 0; k < MM_ITEMS; ++k)
        if (r->item[k].by == mine && marsh_flying(r->item[k].state)) marsh_item_return(k);
    spyro_mp_net_send_msg(r, sizeof *r);
}

static void marsh_receive(const uint8_t* msg, int from) {
    MarshRoom in, *r = &marsh.room;
    memcpy(&in, msg, sizeof in);
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == spyro_mp_net_my_slot()) return;
    r->facts |= in.facts & (MM_WON_THIEVES | MM_WON_PENCIL | MM_HUNT);
    r->caught |= in.caught & 15;
    for (int k = 0; k < MM_ITEMS; ++k) {
        MarshItem *t = &r->item[k], *o = &in.item[k];
        if (!o->seq || !o->by) continue;
        const int8_t newer = t->seq ? (int8_t)(o->seq - t->seq) : 1;
        if (newer > 0 || (!newer && (o->by < t->by || (o->by == t->by && o->by == from + 1)))) *t = *o;
    }
    for (int k = 0; k < MM_TRADERS; ++k) {
        MarshTrader *t = &r->trader[k], *o = &in.trader[k];
        if (!o->phase || t->phase == 2) continue;
        if (o->phase > t->phase || o->by < t->by || (o->by == t->by && o->by == from + 1)) *t = *o;
    }
    marsh.peer[from] = in;
    marsh.heard[from] = g_frame ? g_frame : 1;
}

/* We left the room: nobody else will finish what we were shown. */
static void marsh_leave(void) {
    if (marsh.loaded && !marsh.reload && g_cpu && marsh.base == psx_mod_read_word(W_MOBYS_PTR) &&
        psx_mod_read_word(W_LEVEL_ADDR) == W_MARSH && psx_mod_read_word(W_LEVEL_TICK) >= marsh.tick) {
        const uint32_t base = g_base;
        g_base = marsh.base;
        marsh.present = 0;
        for (int k = 0; k < MM_ITEMS; ++k) {
            const uint32_t m = marsh_moby(marsh_item[k]);
            if (gone_byte(m) || psx_mod_read_byte(m + 0x48) != W_STATE_COPY) continue;
            marsh_item_return(k);
            psx_mod_write_byte(m + 0x48, 0);
            psx_mod_write_byte(m + 0x4C, 0x20);
            moby_place(m, (const uint32_t*)marsh.rest[k], psx_mod_read_word(m + 0x44));
        }
        for (int k = 0; k < MM_TRADERS; ++k)
            if (!marsh.room.trader[k].phase) marsh_link(k, 1);
            else if (psx_mod_read_byte(marsh_moby(marsh_deal[k].moby) + 0x48) == W_STATE_COPY) marsh_deal_end(k);
        marsh_items_tick();
        marsh_traders_tick();
        g_base = base;
    }
    memset(&marsh, 0, sizeof marsh);
}

static void marsh_tick(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    marsh.present = 1u << me->slot;
    for (int i = 0; i < n; ++i) if (peers[i].cur.level == W_MARSH) marsh.present |= 1u << peers[i].slot;
    for (int slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!(marsh.present & (1u << slot))) marsh.heard[slot] = 0;
    if (marsh.present != 1u << me->slot) marsh.shared = 1;
    if (marsh.reload || marsh.base != g_base || tick < marsh.tick) {
        const int alone = !marsh_company();
        marsh.reload = marsh.loaded = 0;
        marsh.struck = marsh.thieves_since = 0;
        memset(marsh.fled, 0, sizeof marsh.fled);
        memset(marsh.hit, 0, sizeof marsh.hit);
        memset(marsh.still, 0, sizeof marsh.still);
        memset(marsh.orphan, 0, sizeof marsh.orphan);
        memset(marsh.widow, 0, sizeof marsh.widow);
        marsh.base = g_base;
        marsh.room.leads = 0;
        if (alone) memset(&marsh.room, 0, sizeof marsh.room);   /* the native checkpoint decides */
    }
    marsh.tick = tick;
    if (tick < 5) return;
    marsh_sample();
    if (marsh_company() || marsh.shared) {
        marsh_thieves_tick();
        marsh_items_tick();
        marsh_traders_tick();
        marsh_professor_tick();
        marsh_orbs_tick();
    }
    marsh.loaded = 1;
    int busy = 0;
    for (int k = 0; k < MM_ITEMS; ++k) busy |= marsh.room.item[k].by == me->slot + 1 && marsh_flying(marsh.room.item[k].state);
    for (int k = 0; k < MM_TRADERS; ++k) busy |= marsh.room.trader[k].by == me->slot + 1 && marsh.room.trader[k].phase == 1;
    if (n && (marsh.dirty || g_frame % (busy ? 3 : 20) == 0)) marsh_send();
}

/* A brute's victim has its copy on top of them (sub-state 2). Ours skips to what it
 * does next, walking away, with the same timer the game gives it. */
static int marsh_squashing(const Snapshot* s) {
    return !s->gone && s->type == W_MARSH_BRUTE && s->src[0x49] == 2;
}

static int marsh_moby_word(const Snapshot* s, uint32_t off, uint32_t* word) {
    if (off == 0x48 && marsh_squashing(s)) *word = (*word & ~0xFF00u) | 0x300u;
    return 1;
}

static int marsh_ai_word(const Snapshot* s, int off, uint32_t* word) {
    if (!off && marsh_squashing(s)) *word = 0x78;
    return 1;
}

static int marsh_awarded(void) { return psx_mod_read_byte(W_MARSH_ORBS) || psx_mod_read_byte(W_TALISMANS + 22); }

static void marsh_on_leave(unsigned why) {
    (void)why;
    marsh_leave();
}

static void marsh_paused(uint32_t state) {
    if (state == 1 || state == 4) marsh_idle_send();
}

static int marsh_on_receive(const Packet* p) {
    if (!room_packet(p, W_MARSH, sizeof(MarshRoom))) return 0;
    if (marsh_active()) marsh_receive(p->msg, p->from);
    return 1;
}

static void marsh_on_tick(const Tick* t) {
    if (marsh_active()) marsh_tick(t->me, t->peers, t->n_peers);
}

const LevelModule marsh_level = {
    .id = W_MARSH,
    .leave = marsh_on_leave,
    .paused = marsh_paused,
    .receive = marsh_on_receive,
    .tick = marsh_on_tick,
    .awarded = marsh_awarded,
    .shares_items = 1,
    .reload = marsh_reload,
    .local_actor = marsh_local,
    .held = marsh_held,
    .moby_word = marsh_moby_word,
    .ai_word = marsh_ai_word,
};
