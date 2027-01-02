/* Plays native/shared/challenge.c with simulated players over a bad network. See run.sh.
 *   challenge_test [rooms per scenario] [first seed]
 * Each client has its own copy of the actors and its own, late, view of who is in the level. */
#include "../native/shared/challenge.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { N = 4, T = 8, QUEUE = 4096, SCENE = 60, CALM = 1500, LIMIT = 6000 };

typedef struct {
    Challenge c;
    int in, dead, away, near, egg, scene, zap;   /* counters of ticks left, or flags */
    int actor[T];                                /* 1: it stands in this client's level */
    uint32_t cursor;
    uint16_t began;
    uint32_t done;                               /* targets seen down in round `began` */
} Client;

typedef struct { int at, from, to, len; uint8_t data[CHALLENGE_MSG_MAX]; } Mail;

typedef struct {
    const char* name;
    int players, delay, loss;            /* ticks, percent */
    int die, leave, fail, revive, far;   /* chances in 10000 a tick, in the first CALM ticks */
    int lead, flags, goal;
} Scenario;

static Client s_cl[N];
static Mail s_mail[QUEUE];
static int s_top;                       /* places of s_mail in use, holes included */
static int s_late[N][N];                 /* ticks since i last heard of j. The game tells it 30 times a second */
static int s_seen[N][N][3];              /* what i knows of j: present, dead, near */
static uint32_t s_rng;
static int s_idle;                      /* nobody hits by themselves */
static int s_now, s_scenes, s_double, s_failed;
static const Scenario* s_sc;
static ChallengeDef s_def;
static unsigned s_seed;

static int rnd(int n) { s_rng ^= s_rng << 13; s_rng ^= s_rng >> 17; s_rng ^= s_rng << 5; return (int)(s_rng % (unsigned)n); }
static int chance(int p) { return rnd(10000) < p; }

static void wrong(const char* what) {
    if (!s_failed++) printf("  FAIL %s, seed %u, tick %d: %s\n", s_sc->name, s_seed, s_now, what);
}

static void post(int from, const uint8_t* data, int len) {
    for (int to = 0; to < s_sc->players; ++to) {
        if (to == from) continue;
        for (int copy = 0; copy < 1 + (rnd(100) < 5); ++copy) {
            if (rnd(100) < s_sc->loss) continue;
            int k = 0;
            while (k < QUEUE && s_mail[k].len) ++k;
            if (k >= s_top) s_top = k + 1;
            if (k == QUEUE) { wrong("the queue is full"); return; }
            s_mail[k] = (Mail){ s_now + 1 + rnd(s_sc->delay + 1), from, to, len, {0} };
            memcpy(s_mail[k].data, data, (size_t)len);
        }
    }
}

static void load(Client* p) {
    for (int k = 0; k < T; ++k) p->actor[k] = 1;
    challenge_rebuilt(&p->c);
}

static void enter(int i) {
    Client* p = &s_cl[i];
    const int egg = p->egg;
    memset(p, 0, sizeof *p);
    p->in = p->near = 1;
    p->egg = egg;
    challenge_init(&p->c, &s_def);
    p->c.view.slot = i;
    load(p);
    if (egg) challenge_award(&p->c);
}

/* Forgets the last places once they are empty. */
static void tidy(void) { while (s_top && !s_mail[s_top - 1].len) --s_top; }

static void view(int i, ChallengeView* v) {
    *v = (ChallengeView){ .frame = (uint32_t)s_now, .slot = i };
    for (int j = 0; j < s_sc->players; ++j) {
        const int self = i == j, now[3] = { s_cl[j].in, s_cl[j].dead > 0, s_cl[j].near };
        if (self || rnd(s_sc->delay + 1) == 0 || ++s_late[i][j] > 2 * s_sc->delay) { memcpy(s_seen[i][j], now, sizeof now); s_late[i][j] = 0; }
        if (s_seen[i][j][0]) v->present |= 1u << j;
        if (s_seen[i][j][1]) v->dead |= 1u << j;
        if (s_seen[i][j][2]) v->near |= 1u << j;
    }
}

/* One tick of one client, in the order that challenge.h asks for. */
static void play(int i, int wild) {
    Client* p = &s_cl[i];
    Challenge* c = &p->c;
    if (!p->in) {
        if (--p->away <= 0) enter(i);
        else {                       /* its mail is for a level it is not in */
            for (int k = 0; k < s_top; ++k) if (s_mail[k].len && s_mail[k].to == i && s_mail[k].at <= s_now) s_mail[k].len = 0;
            return;
        }
    }
    if (p->dead) {
        if (!--p->dead) load(p);
    } else if (wild && chance(s_sc->leave)) {
        p->in = 0; p->away = 60 + rnd(200); p->scene = 0;
        return;
    } else if (wild && chance(s_sc->die)) {
        p->dead = 60 + rnd(60); p->scene = 0;
        challenge_lost(c);
    } else if (!p->scene) {
        if (wild && chance(s_sc->far)) p->near = !p->near;
        if (!wild) p->near = 1;
        if (wild && chance(s_sc->fail)) challenge_restart(c, p->began);
        const int k = rnd(T);
        if (!s_idle && p->near && chance(wild ? 150 : 400) && p->actor[k]) { p->actor[k] = 0; challenge_hit(c, k); }
        else if (wild && chance(s_sc->revive) && !p->actor[k] && challenge_done(c, k)) { p->actor[k] = 1; challenge_undo(c, k); }
        if (s_sc->lead && p->near && !c->lead.who && chance(300)) challenge_lead(c);
    }
    for (int k = 0; k < s_top; ++k)
        if (s_mail[k].len && s_mail[k].to == i && s_mail[k].at <= s_now) {
            if (!challenge_receive(c, s_mail[k].from, s_mail[k].data, s_mail[k].len)) wrong("a message was not taken");
            s_mail[k].len = 0;
        }
    tidy();
    ChallengeView v;
    view(i, &v);
    challenge_tick(c, &v);
    if (challenge_leads(c) && !p->dead) {
        uint32_t cursor;
        memcpy(&cursor, c->script, 4);
        ++cursor;
        challenge_script(c, &cursor, sizeof cursor);
    }
    uint8_t out[CHALLENGE_MSG_MAX];
    const int len = challenge_pack(c, out);
    if (len > CHALLENGE_MSG_MAX) wrong("the message is too long");
    if (len) post(i, out, len);

    if (p->dead) return;
    uint32_t done = 0;
    for (int k = 0; k < T; ++k) done |= (uint32_t)challenge_done(c, k) << k;
    if (!s_sc->revive && p->began == challenge_attempt(c) && (p->done & ~done)) wrong("a target that was down came back");
    p->done = done;
    p->began = challenge_attempt(c);
    if (challenge_rebuild(c)) load(p);
    for (int k = 0; k < T; ++k) p->actor[k] = !challenge_done(c, k);
    const int goal = s_def.goal ? s_def.goal : T;
    if (challenge_shown(c) >= goal && !c->awarded && !challenge_mine(c)) wrong("the script saw the goal without being the finisher");
    if (c->awarded) p->egg = 1;
    /* The native script: with the goal reached it zaps and talks, on this client alone. */
    if (p->scene && !challenge_mine(c)) p->scene = 0;
    if (!p->scene && !c->awarded && challenge_shown(c) >= goal) {
        for (int j = 0; j < s_sc->players; ++j) if (j != i && s_cl[j].in && s_cl[j].scene) ++s_double;
        p->scene = SCENE;
        challenge_take(c);
    }
    if (p->scene && !--p->scene) { ++s_scenes; p->egg = 1; challenge_award(c); }
}

static int room(const Scenario* sc, unsigned seed) {
    s_sc = sc; s_seed = seed; s_rng = seed * 2654435761u + 12345u;
    if (!s_rng) s_rng = 1;
    s_def = (ChallengeDef){ 11, 2, T, (uint8_t)sc->goal, (uint8_t)sc->flags };
    s_scenes = s_double = 0;
    memset(s_mail, 0, sizeof s_mail); s_top = 0; memset(s_seen, 0, sizeof s_seen); memset(s_cl, 0, sizeof s_cl);
    for (int i = 0; i < sc->players; ++i) { s_cl[i].away = 1 + rnd(40); }
    int calm = 0, wild = sc->die || sc->leave || sc->fail || sc->revive || sc->far;
    for (s_now = 1; s_now < LIMIT; ++s_now) {
        for (int i = 0; i < sc->players; ++i) play(i, wild && s_now < CALM);
        int all = s_now > (wild ? CALM : 0);
        for (int i = 0; i < sc->players; ++i) all = all && s_cl[i].in && s_cl[i].c.awarded;
        if (all && ++calm > 200) break;
    }
    if (s_now >= LIMIT) { wrong("nobody could finish it"); return 0; }
    /* Everybody ends with the same thing. */
    for (int i = 1; i < sc->players; ++i) {
        const Challenge *a = &s_cl[0].c, *b = &s_cl[i].c;
        if (!s_cl[i].egg) wrong("somebody is left without the prize");
        if (a->finisher.who && b->finisher.who && a->attempt == b->attempt &&
            (a->finisher.who != b->finisher.who || memcmp(a->event, b->event, sizeof a->event))) wrong("they disagree");
    }
    return s_now;
}

/* Whoever starts a round dies or leaves, and two start it at once. */
static void leads(unsigned seed) {
    static const Scenario sc = { "the leader goes", 3, 8, 15, 0, 0, 0, 0, 0, 1, 0, 0 };
    s_sc = &sc; s_seed = seed; s_rng = seed * 2654435761u + 999u;
    s_def = (ChallengeDef){ 11, 2, T, 0, CHALLENGE_LEAD_FOLLOWS };
    memset(s_mail, 0, sizeof s_mail); s_top = 0; memset(s_seen, 0, sizeof s_seen); memset(s_cl, 0, sizeof s_cl);
    for (int i = 0; i < 3; ++i) enter(i);
    int first = -1;
    for (s_now = 1; s_now < 900; ++s_now) {
        if (s_now == 20) { challenge_lead(&s_cl[1].c); challenge_lead(&s_cl[2].c); }
        for (int i = 0; i < 3; ++i) {
            s_idle = 1; play(i, 0); s_idle = 0;
        }
        if (s_now == 100 || s_now == 500 || s_now == 899) {
            int n = 0, who = -1;
            for (int i = 0; i < 3; ++i) if (s_cl[i].in && challenge_leads(&s_cl[i].c)) { ++n; who = i; }
            if (n != 1) wrong("there is not one leader");
            else {
                uint32_t cursor;
                memcpy(&cursor, s_cl[who].c.script, 4);
                if (cursor + 220 < (uint32_t)(s_now - 20)) wrong("the round went back");
                if (s_now == 500 && who == first) wrong("the one who died still leads");
                first = who;
            }
            if (s_now == 100 && who >= 0) s_cl[who].dead = 300;
            if (s_now == 500 && who >= 0) { s_cl[who].in = 0; s_cl[who].away = 9999; s_cl[who].scene = 0; }
        }
    }
}

/* Two fall in the same moment: the round starts over, once. If one is still up, it goes on. */
static void falls(unsigned seed, int both) {
    static const Scenario sc = { "falling together", 2, 8, 15, 0, 0, 0, 0, 0, 0, 0, 0 };
    s_sc = &sc; s_seed = seed; s_rng = seed * 2654435761u + 77u;
    s_def = (ChallengeDef){ 11, 2, T, 0, 0 };
    memset(s_mail, 0, sizeof s_mail); s_top = 0; memset(s_seen, 0, sizeof s_seen); memset(s_cl, 0, sizeof s_cl);
    for (int i = 0; i < 2; ++i) enter(i);
    for (s_now = 1; s_now < 400; ++s_now) {
        if (s_now == 50) { s_cl[0].actor[3] = 0; challenge_hit(&s_cl[0].c, 3); }
        for (int i = 0; i < 2; ++i) {
            if ((i == 0 && s_now == 120) || (both && i == 1 && s_now == 123)) { s_cl[i].dead = 110; challenge_lost(&s_cl[i].c); }
            s_idle = 1; play(i, 0); s_idle = 0;
        }
    }
    for (int i = 0; i < 2; ++i) {
        if (s_cl[i].c.attempt != (both ? 1 : 0)) wrong(both ? "it did not start over once" : "one death stopped the other player");
        if (challenge_count(&s_cl[i].c) != (both ? 0 : 1)) wrong("the targets are not as they should be");
    }
}

static void quiet(const Scenario* sc, unsigned seed) {
    s_sc = sc; s_seed = seed; s_rng = seed * 2654435761u + 5u;
    s_def = (ChallengeDef){ 11, 2, T, 0, 0 };
    memset(s_mail, 0, sizeof s_mail); s_top = 0; memset(s_seen, 0, sizeof s_seen); memset(s_cl, 0, sizeof s_cl);
}

static void step(int ticks) {
    s_idle = 1;
    while (ticks--) {
        ++s_now;
        for (int i = 0; i < s_sc->players; ++i) play(i, 0);
    }
    s_idle = 0;
}

/* The cases that chance seldom brings, one by one. */
static void cases(unsigned seed) {
    static const Scenario sc = { "single cases", 3, 8, 15, 0, 0, 0, 0, 0, 0, 0, 0 };
    /* Whoever has the prize leaves for good, before or during the scene, or stays down. */
    for (int how = 0; how < 3; ++how) {
        quiet(&sc, seed);
        for (int i = 0; i < 3; ++i) enter(i);
        s_now = 0; step(150);           /* time to see each other */
        for (int k = 0; k < T; ++k) challenge_hit(&s_cl[2].c, k);
        step(how ? 70 : 10);     /* time for its messages to leave */
        if (how && !s_cl[2].scene) wrong("the last to hit has no scene");
        s_cl[2].scene = 0;
        if (how == 2) s_cl[2].dead = 5000; else { s_cl[2].in = 0; s_cl[2].away = 5000; }
        step(400);
        if (!s_cl[0].egg || !s_cl[1].egg) wrong("nobody took over the prize");
    }
    /* Somebody joins when nothing is going on. */
    quiet(&sc, seed);
    enter(0); enter(1); s_cl[2].away = 5000;
    s_now = 0; step(30);
    challenge_hit(&s_cl[0].c, 1); challenge_hit(&s_cl[1].c, 6);
    step(100);
    s_cl[2].away = 1; step(200);
    if (challenge_count(&s_cl[2].c) != 2) wrong("who joined late lacks what was done");
    /* Their state arrives before we see them: we are not alone, so the prize is not ours. */
    Challenge full, late;
    uint8_t out[CHALLENGE_MSG_MAX];
    challenge_init(&full, &s_def);
    challenge_init(&late, &s_def);
    const ChallengeView both = { 1, 1, 7, 0, 7 }, me = { 1, 2, 4, 0, 4 };
    full.view = both;
    for (int k = 0; k < T; ++k) challenge_hit(&full, k);
    challenge_receive(&late, 1, out, challenge_pack(&full, out));
    challenge_tick(&late, &me);
    if (challenge_count(&late) != T || challenge_mine(&late)) wrong("who has just joined took the prize");
    /* A target comes back by the hand of somebody who had done nothing yet. */
    challenge_hit(&s_cl[0].c, 2); challenge_hit(&s_cl[0].c, 3);
    step(200);
    if (!challenge_undo(&s_cl[2].c, 2)) wrong("it could not come back");
    s_cl[0].done = s_cl[1].done = s_cl[2].done = 0;
    for (int k = 0; k < 200; ++k) { step(1); s_cl[0].done = s_cl[1].done = s_cl[2].done = 0; }
    for (int i = 0; i < 3; ++i) if (challenge_done(&s_cl[i].c, 2) || challenge_count(&s_cl[i].c) != 3) wrong("what came back is still down");
    /* A hit on an actor of the round before. */
    challenge_restart(&s_cl[0].c, 0);
    if (challenge_hit(&s_cl[0].c, 4)) wrong("a hit of the round before counted");
    if (challenge_restart(&s_cl[0].c, 0)) wrong("one failure started it over twice");
    step(200);
    for (int i = 0; i < 3; ++i) if (challenge_attempt(&s_cl[i].c) != 1 || challenge_count(&s_cl[i].c)) wrong("they are not in the new round");
    /* The clock runs out for one while another gives the last hit. The win stays. */
    for (int k = 0; k < T; ++k) challenge_hit(&s_cl[1].c, k);
    step((int)(seed % 3));
    s_cl[0].done = 0;
    challenge_restart(&s_cl[0].c, 1);
    step(600);
    for (int i = 0; i < 3; ++i) if (!s_cl[i].egg) wrong("the prize was lost");
}

/* Damaged or foreign messages change nothing and read nothing past their end. */
static void noise(unsigned seed) {
    static const Scenario sc = { "noise", 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 };
    s_sc = &sc; s_seed = seed; s_rng = seed + 1; s_now = 1;
    s_def = (ChallengeDef){ 11, 2, T, 0, 0 };
    Challenge c;
    challenge_init(&c, &s_def);
    ChallengeView v = { 1, 0, 3, 0, 3 };
    challenge_tick(&c, &v);
    uint8_t good[CHALLENGE_MSG_MAX];
    const int len = challenge_pack(&c, good);
    if (!len) { wrong("nothing to send"); return; }
    for (int k = 0; k < len; ++k) {
        uint8_t* cut = malloc((size_t)k + 1);
        memcpy(cut, good, (size_t)k);
        const Challenge was = c;
        challenge_receive(&c, 1, cut, k);
        if (memcmp(&was, &c, sizeof c)) wrong("a short message was used");
        free(cut);
    }
    uint8_t other[CHALLENGE_MSG_MAX];
    memcpy(other, good, sizeof other); other[1] = 9;
    if (challenge_receive(&c, 1, other, len)) wrong("it took a message of another challenge");
    memcpy(other, good, sizeof other); other[10] = 200;
    const Challenge was = c;
    challenge_receive(&c, 1, other, len);
    if (memcmp(&was, &c, sizeof c)) wrong("it took a player who cannot exist");
}

int main(int argc, char** argv) {
    const int rooms = argc > 1 ? atoi(argv[1]) : 3000;
    const unsigned first = argc > 2 ? (unsigned)atoi(argv[2]) : 1;
    /*                        players delay loss  die leave fail revive far  lead flags goal */
    static const Scenario all[] = {
        { "alone",                  1,  0,  0,   0,  0,  0,  0,  0,  0, 0, 0 },
        { "two, good network",      2,  3,  0,   0,  0,  0,  0,  0,  0, 0, 0 },
        { "four, good network",     4,  5,  2,   0,  0,  0,  0,  0,  0, 0, 0 },
        { "four, bad network",      4,  9, 25,   0,  0,  0,  0,  0,  0, 0, 0 },
        { "six of eight",           4,  6,  5,   0,  0,  0,  0,  0,  0, 0, 6 },
        { "targets come back",      3,  6, 10,   0,  0,  0, 60,  0,  0, 0, 0 },
        { "deaths",                 3,  6, 10,  30,  0,  0,  0,  0,  0, 0, 0 },
        { "players come and go",    4,  6, 10,   0, 20,  0,  0,  0,  0, 0, 0 },
        { "the round fails",        3,  6, 10,   0,  0, 20,  0,  0,  0, 0, 0 },
        { "everything, led",        4,  9, 20,  20, 12, 10, 20, 50,  1, CHALLENGE_LEAD_FOLLOWS, 0 },
    };
    int failed = 0;
    for (size_t s = 0; s < sizeof all / sizeof all[0]; ++s) {
        const Scenario* sc = &all[s];
        const int churn = sc->die || sc->leave;
        long scenes = 0, twice = 0, extra = 0;
        s_failed = 0;
        for (int k = 0; k < rooms; ++k) {
            room(sc, first + (unsigned)k);
            scenes += s_scenes; twice += s_double > 0; extra += s_scenes > 1;
            if (!churn && s_scenes != 1) wrong("the reward scene did not play exactly once");
            if (!churn && s_double) wrong("two players saw the reward scene");
        }
        printf("%-22s %s  rooms %d, scenes %ld, with two at once %ld, repeated %ld\n",
               sc->name, s_failed ? "FAIL" : "ok  ", rooms, scenes, twice, extra);
        failed += s_failed;
    }
    s_failed = 0;
    for (int k = 0; k < rooms; ++k) leads(first + (unsigned)k);
    printf("%-22s %s\n", "the leader goes", s_failed ? "FAIL" : "ok"); failed += s_failed; s_failed = 0;
    for (int k = 0; k < rooms; ++k) { falls(first + (unsigned)k, 0); falls(first + (unsigned)k, 1); }
    printf("%-22s %s\n", "falling together", s_failed ? "FAIL" : "ok"); failed += s_failed; s_failed = 0;
    for (int k = 0; k < rooms; ++k) cases(first + (unsigned)k);
    printf("%-22s %s\n", "single cases", s_failed ? "FAIL" : "ok"); failed += s_failed; s_failed = 0;
    noise(first);
    printf("%-22s %s\n", "damaged messages", s_failed ? "FAIL" : "ok"); failed += s_failed;
    printf(failed ? "%d failures\n" : "all passed\n", failed);
    return failed != 0;
}
