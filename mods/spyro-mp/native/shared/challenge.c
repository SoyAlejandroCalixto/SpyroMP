/* One challenge played by several people. See challenge.h.
 *
 * There is no server for this. Each client keeps the whole state and merges what the others send,
 * so a lost, repeated or late message does no harm: the next one carries everything again.
 * What only one client may decide, such as who gets the prize, is for the lowest slot in the
 * level. If it does not answer, the next one decides, and the merge settles any double answer. */
#include "challenge.h"
#include <string.h>

enum { EVENT_DONE = 16, EVENT_SLOT = 15, EVENT_CLOCK = 5 };
#define CLOCK_MAX 0x3FFFFFFu
#define TAG 'c'

enum {                       /* ticks */
    SETTLE = 12,             /* another last hit may still be on its way */
    RANK = 75,               /* how long each slot waits for the one before it */
    GONE = 20,               /* the finisher or the leader left or died */
    IDLE = 600,              /* the finisher never began the scene */
    AWAY = 90,               /* the leader is not beside its round */
    HEARD = 12,              /* whoever wrote is there, even if the game has not told us */
    LOST = 90,               /* for a partner who fell at the same time */
    REFRESH = 30,
    HURRY = 5,               /* the same between the last hit and the prize */
    COPIES = 3, COPY_GAP = 3
};

static uint32_t bit(int slot) { return 1u << slot; }

static int goal(const Challenge* c) { return c->def->goal ? c->def->goal : c->def->targets; }

static int others(const Challenge* c) { return (c->view.present & ~bit(c->view.slot)) != 0; }

static uint32_t alive(const Challenge* c) { return c->view.present & ~c->view.dead; }

static void changed(Challenge* c) {
    c->sends = COPIES;
    c->next_send = c->view.frame;
}

/* How many are before us to decide. Those who are dead go last. */
static uint32_t rank(const Challenge* c) {
    const uint32_t up = alive(c), me = bit(c->view.slot);
    uint32_t before = up & me ? up & (me - 1) : up | (c->view.present & (me - 1)), n = 0;
    for (; before; before &= before - 1) ++n;
    return n;
}

/* Since when something holds. 0: it does not. */
static int held(const Challenge* c, uint32_t* since, int holds, uint32_t ticks) {
    if (!holds) { *since = 0; return 0; }
    if (!*since) *since = c->view.frame ? c->view.frame : 1;
    return c->view.frame - *since >= ticks;
}

void challenge_init(Challenge* c, const ChallengeDef* def, int slot) {
    memset(c, 0, sizeof *c);
    c->def = def;
    c->view.slot = slot;
}

int challenge_done(const Challenge* c, int k) {
    if (k < 0 || k >= c->def->targets) return 0;
    /* Once somebody has won, a target that came back in that same moment is down too, or
     * the count would stay short for ever. */
    return (c->event[k] & EVENT_DONE) != 0 || (c->finisher.who && goal(c) == c->def->targets);
}

int challenge_count(const Challenge* c) {
    int n = 0;
    for (int k = 0; k < c->def->targets; ++k) n += challenge_done(c, k);
    return c->finisher.who && n < goal(c) ? goal(c) : n;
}

/* All the targets are down, whoever gets the prize. From here a failure comes too late. */
static int won(const Challenge* c) { return c->finisher.who || challenge_count(c) >= goal(c); }

int challenge_mine(const Challenge* c) {
    return !c->awarded && c->finisher.who == c->view.slot + 1;
}

int challenge_shown(const Challenge* c) {
    const int n = challenge_count(c);
    return n >= goal(c) && !c->awarded && !challenge_mine(c) ? goal(c) - 1 : n;
}

int challenge_leads(const Challenge* c) { return !c->awarded && c->lead.who == c->view.slot + 1; }

uint16_t challenge_attempt(const Challenge* c) { return c->attempt; }

int challenge_rebuild(const Challenge* c) {
    return c->world != c->attempt && !c->finisher.who && !c->awarded;
}

void challenge_rebuilt(Challenge* c) { c->world = c->attempt; }

static int happened(Challenge* c, int k, int done) {
    if (k < 0 || k >= c->def->targets || c->awarded || c->finisher.who || c->world != c->attempt ||
        challenge_done(c, k) == done || c->clock >= CLOCK_MAX) return 0;
    c->event[k] = (++c->clock << EVENT_CLOCK) | (done ? EVENT_DONE : 0u) | (uint32_t)c->view.slot;
    changed(c);
    return 1;
}

int challenge_hit(Challenge* c, int k) { return happened(c, k, 1); }
int challenge_undo(Challenge* c, int k) { return happened(c, k, 0); }

int challenge_restart(Challenge* c, uint16_t attempt) {
    if (attempt != c->attempt || won(c) || c->awarded || c->attempt == UINT16_MAX) return 0;
    ++c->attempt;
    memset(c->event, 0, sizeof c->event);
    memset(c->script, 0, sizeof c->script);
    c->script_turn = 0;
    ++c->lead.term;
    c->lead.who = 0;
    c->full_since = c->lost_since = 0;
    changed(c);
    return 1;
}

void challenge_lost(Challenge* c) { c->lost_since = c->view.frame ? c->view.frame : 1; }

void challenge_take(Challenge* c) {
    if (!challenge_mine(c) || c->finisher.taken) return;
    c->finisher.taken = 1;
    changed(c);
}

void challenge_award(Challenge* c) {
    if (c->awarded) return;
    c->awarded = 1;
    changed(c);
}

int challenge_lead(Challenge* c) {
    if (c->awarded || c->finisher.who || (c->lead.who && !challenge_leads(c))) return 0;
    if (challenge_leads(c)) return 1;
    ++c->lead.term;
    c->lead.who = (uint8_t)(c->view.slot + 1);
    changed(c);
    return 1;
}

void challenge_script(Challenge* c, const void* data, int len) {
    if (!challenge_leads(c) || len < 0 || len > CHALLENGE_SCRIPT || !memcmp(c->script, data, (size_t)len)) return;
    memcpy(c->script, data, (size_t)len);
    ++c->script_turn;
    if (!c->sends) { c->sends = 1; if ((int32_t)(c->next_send - c->view.frame) > COPY_GAP) c->next_send = c->view.frame + COPY_GAP; }
}

/* ---- who decides what ---- */

static int lowest(uint32_t mask) {
    for (int i = 0; i < CHALLENGE_PLAYERS; ++i) if (mask & bit(i)) return i + 1;
    return 0;
}

/* The last to hit who can still receive it, then anybody beside the targets, then anybody. */
static int choose_finisher(const Challenge* c, uint32_t can) {
    uint32_t last = 0;
    for (int k = 0; k < c->def->targets; ++k)
        if (c->event[k] > last && (c->event[k] & EVENT_DONE) && (can & bit(c->event[k] & EVENT_SLOT)))
            last = c->event[k];
    if (last) return (int)(last & EVENT_SLOT) + 1;
    return can & c->view.near ? lowest(can & c->view.near) : lowest(can);
}

static void tick_finisher(Challenge* c) {
    if (c->awarded) return;
    if (!c->finisher.who) {
        const uint32_t wait = others(c) ? SETTLE + RANK * rank(c) : 0;
        if (!held(c, &c->full_since, challenge_count(c) >= goal(c), wait)) return;
        const int who = choose_finisher(c, alive(c));
        if (!who) return;
        c->finisher = (ChallengeTurn){ (uint16_t)(c->finisher.term + 1), (uint8_t)who, 0 };
        changed(c);
        return;
    }
    const uint32_t holder = bit(c->finisher.who - 1), can = alive(c) & ~holder;
    const int bad = !(alive(c) & holder), idle = !bad && !c->finisher.taken;
    if (!held(c, &c->finisher_bad, can && (bad || idle), (idle ? IDLE : GONE) + RANK * rank(c))) return;
    c->finisher = (ChallengeTurn){ (uint16_t)(c->finisher.term + 1), (uint8_t)choose_finisher(c, can), 0 };
    c->finisher_bad = 0;
    changed(c);
}

static void tick_lead(Challenge* c) {
    if (!c->lead.who || c->awarded || c->finisher.who) return;
    const uint32_t holder = bit(c->lead.who - 1), can = alive(c) & c->view.near & ~holder;
    const int gone = !(c->view.present & holder), down = can && !(alive(c) & holder);
    const int away = (c->def->flags & CHALLENGE_LEAD_FOLLOWS) && can && !(c->view.near & holder);
    if (!held(c, &c->lead_bad, gone || down || away, (gone || down ? GONE : AWAY) + RANK * rank(c))) return;
    ++c->lead.term;
    c->lead.who = (uint8_t)lowest(can);
    c->lead_bad = 0;
    changed(c);
}

/* A death counts for the round when nobody else is playing it. A partner who died in the same
 * moment still looks alive for a while, so look again until the reload. */
static void tick_lost(Challenge* c) {
    if (!c->lost_since) return;
    if (!(alive(c) & c->view.near & ~bit(c->view.slot))) challenge_restart(c, c->attempt);
    if (c->view.frame - c->lost_since >= LOST) c->lost_since = 0;
}

void challenge_tick(Challenge* c, const ChallengeView* view) {
    c->view = *view;
    c->view.present |= bit(view->slot);
    /* On entering, the state of the others can arrive before they are seen. Without this we
     * would think we are alone and give ourselves the prize. */
    for (int i = 0; i < CHALLENGE_PLAYERS; ++i) {
        if (c->heard & bit(i)) c->heard_at[i] = view->frame + HEARD;
        if (c->heard_at[i] && (int32_t)(c->heard_at[i] - view->frame) > 0) c->view.present |= bit(i);
    }
    c->heard = 0;
    tick_lost(c);
    tick_finisher(c);
    tick_lead(c);
}

/* ---- messages ---- */

static uint8_t* put(uint8_t* p, uint32_t v, int n) {
    for (; n--; v >>= 8) *p++ = (uint8_t)v;
    return p;
}

static uint32_t take(const uint8_t** p, int n) {
    uint32_t v = 0;
    for (int k = 0; k < n; ++k) v |= (uint32_t)*(*p)++ << (8 * k);
    return v;
}

int challenge_pack(Challenge* c, uint8_t* out) {
    if ((int32_t)(c->view.frame - c->next_send) < 0) return 0;
    if (c->sends) --c->sends;
    c->next_send = c->view.frame + (c->sends ? COPY_GAP : won(c) && !c->awarded ? HURRY : REFRESH);
    if (!others(c)) return 0;
    uint8_t* p = put(out, TAG, 1);
    p = put(p, c->def->id, 1);
    p = put(p, c->def->level, 2);
    p = put(p, c->def->targets, 1);
    p = put(p, c->awarded, 1);
    p = put(p, c->attempt, 2);
    const ChallengeTurn* turns[] = { &c->finisher, &c->lead };
    for (int i = 0; i < 2; ++i) {
        p = put(p, turns[i]->term, 2);
        p = put(p, turns[i]->who, 1);
        p = put(p, turns[i]->taken, 1);
    }
    p = put(p, c->script_turn, 2);
    memcpy(p, c->script, CHALLENGE_SCRIPT);
    p += CHALLENGE_SCRIPT;
    for (int k = 0; k < c->def->targets; ++k) p = put(p, c->event[k], 4);
    return (int)(p - out);
}

/* Two different answers to the same question: the newer one, then the one that has begun, then
 * the lower slot. Every client reaches the same one in any order. */
static int better(const ChallengeTurn* a, const ChallengeTurn* b) {
    if (a->term != b->term) return a->term > b->term;
    if (!a->who != !b->who) return a->who != 0;
    if (a->taken != b->taken) return a->taken;
    return a->who < b->who;
}

int challenge_receive(Challenge* c, int from, const uint8_t* msg, int len) {
    const uint8_t* p = msg;
    if (len < 8 || take(&p, 1) != TAG || take(&p, 1) != c->def->id || take(&p, 2) != c->def->level) return 0;
    if (take(&p, 1) != c->def->targets || len != 18 + CHALLENGE_SCRIPT + 4 * c->def->targets ||
        from < 0 || from >= CHALLENGE_PLAYERS) return 1;
    Challenge in = { .def = c->def };
    in.awarded = (uint8_t)take(&p, 1);
    in.attempt = (uint16_t)take(&p, 2);
    ChallengeTurn* turns[] = { &in.finisher, &in.lead };
    for (int i = 0; i < 2; ++i) {
        turns[i]->term = (uint16_t)take(&p, 2);
        turns[i]->who = (uint8_t)take(&p, 1);
        turns[i]->taken = (uint8_t)take(&p, 1);
        if (turns[i]->who > CHALLENGE_PLAYERS) return 1;
    }
    in.script_turn = (uint16_t)take(&p, 2);
    memcpy(in.script, p, CHALLENGE_SCRIPT);
    p += CHALLENGE_SCRIPT;
    for (int k = 0; k < c->def->targets; ++k) {
        in.event[k] = take(&p, 4);
        if (in.event[k] >> EVENT_CLOCK > CLOCK_MAX) return 1;
    }

    c->heard |= bit(from);
    if (in.awarded && !c->awarded) { c->awarded = 1; changed(c); }
    for (int k = 0; k < c->def->targets; ++k)
        if (in.event[k] >> EVENT_CLOCK > c->clock) c->clock = in.event[k] >> EVENT_CLOCK;

    /* Which round it is. One that was won beats one that started over at the same time. */
    int ahead = (in.attempt > c->attempt) - (in.attempt < c->attempt);
    if (ahead && won(&in) != won(c)) ahead = won(&in) ? 1 : -1;
    if (ahead < 0) {          /* they are behind: tell them soon */
        if (!c->sends) { c->sends = 1; c->next_send = c->view.frame + COPY_GAP; }
        return 1;
    }
    if (ahead > 0) {
        c->attempt = in.attempt;
        memcpy(c->event, in.event, sizeof c->event);
        c->finisher = in.finisher;
        c->lead = in.lead;
        c->script_turn = in.script_turn;
        memcpy(c->script, in.script, sizeof c->script);
        c->full_since = c->finisher_bad = c->lead_bad = c->lost_since = 0;
        return 1;
    }
    for (int k = 0; k < c->def->targets; ++k)
        if (in.event[k] > c->event[k]) c->event[k] = in.event[k];
    if (better(&in.finisher, &c->finisher)) { c->finisher = in.finisher; c->finisher_bad = 0; }
    if (better(&in.lead, &c->lead)) { c->lead = in.lead; c->lead_bad = 0; }
    if (!challenge_leads(c) && (int16_t)(in.script_turn - c->script_turn) > 0) {
        c->script_turn = in.script_turn;
        memcpy(c->script, in.script, sizeof c->script);
    }
    return 1;
}
