/* Colossus: the hockey match. One player runs it with the native coach. The others
 * follow its rink, and send what they do with the puck. */
#include "colossus.h"

/* One coach runs the match. Its phase also drives local zaps,
 * so publish the HUD and the three linked actors separately. All slots
 * below are encoded as slot + 1 (zero means no owner). */
#define HK_PRACTICE 3u  /* wire only. The native HUD stays off. */
#define HK_MODE  0x80066F30u
#define HK_US    0x80066FECu
#define HK_THEM  0x80067084u
#define HK_CLOCK 0x8006708Cu

typedef struct {
    uint32_t xyz[3];
    uint8_t pose[16]; /* animation, rotation, state and visibility */
} HockeyActor;
typedef struct {
    HockeyActor body;
    uint32_t velocity[3];
    uint16_t timer, angle, cooldown;
    uint8_t collision[2];
} HockeyPuck;
typedef struct {
    uint8_t tag, kind, owner, carrier;
    uint32_t match, tick;
    HockeyPuck puck;
} HockeyInput;
typedef struct {
    HockeyInput frame;
    uint8_t mode, us, them, scorer;
    uint32_t clock;
    HockeyActor rink[3];
    uint32_t motion[3][4];
    uint8_t goal[2], round, turn; /* turn: times the match changed hands without a goal */
} HockeyState;
typedef struct {
    uint32_t coach, rink[3], puck;
} HockeyLinks;

static int hockey_remote, hockey_practice;
static struct {
    unsigned owner, match, last, carrier, touch, claim, retries, hit;
    unsigned seen[SPYRO_MP_MAX_PLAYERS], input[SPYRO_MP_MAX_PLAYERS];
    unsigned cpu_state, end_retries, shooter, round, offer_until;
    unsigned turn, lost;          /* lost: since when the owner is gone */
    unsigned quit, quits, left;   /* the owner said it left; we say so; when we did */
    HockeyState last_state;       /* what the owner last told us */
    HockeyState offer;
    HockeyInput shot;
    HockeyState idle;
} hk;

void hockey_reset(void) {
    memset(&hk, 0, sizeof hk);
    hockey_remote = hockey_practice = 0;
}

static uint32_t hockey_coach(void) {
    if (g_level != W_COLOSSUS || g_count <= 22 || !g_base) return 0;
    uint32_t m = g_base + 19 * W_MOBY;
    uint32_t ai = psx_mod_read_word(m);
    if (moby_type(m) != W_COLOSSUS_MONK || !in_ram(ai) ||
        !in_ram(ai + 0x6C) || psx_mod_read_byte(ai) != 5) return 0;
    return m;
}

static int hockey_links(HockeyLinks* l) {
    l->coach = hockey_coach();
    if (!l->coach) return 0;
    uint32_t ai = psx_mod_read_word(l->coach);
    for (unsigned i = 0; i < 3; ++i) {
        unsigned idx = psx_mod_read_word(ai + 0x5C + i * 4);
        if (idx < 20 || idx > 22) return 0;
        uint32_t m = l->rink[i] = g_base + idx * W_MOBY;
        if (moby_type(m) != (i == 2 ? W_HOCKEY_OPPONENT : W_HOCKEY_GOALIE) ||
            !in_ram(psx_mod_read_word(m))) return 0;
    }
    l->puck = psx_mod_read_word(ai + 0x68);
    return in_ram(l->puck) && in_ram(l->puck + W_MOBY) &&
        moby_type(l->puck) == W_HOCKEY_PUCK && !gone_byte(l->puck) &&
        in_ram(psx_mod_read_word(l->puck));
}

static void hockey_actor(uint32_t m, HockeyActor* a, int write) {
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t p = m + 0xC + i * 4;
        if (write) psx_mod_write_word(p, a->xyz[i]);
        else a->xyz[i] = psx_mod_read_word(p);
    }
    for (unsigned i = 0; i < sizeof a->pose; ++i) {
        if (write) psx_mod_write_byte(m + 0x3C + i, a->pose[i]);
        else a->pose[i] = psx_mod_read_byte(m + 0x3C + i);
    }
}

static void hockey_puck(uint32_t m, HockeyPuck* p, int write) {
    uint32_t ai = psx_mod_read_word(m);
    hockey_actor(m, &p->body, write);
    for (unsigned i = 0; i < 3; ++i) {
        if (write) psx_mod_write_word(ai + 4*i, p->velocity[i]);
        else p->velocity[i] = psx_mod_read_word(ai + 4*i);
    }
    if (write) {
        wr16(ai + 0x10, p->timer);
        wr16(ai + 0x12, p->angle);
        wr16(ai + 0x14, p->cooldown);
        wr16(m + 0x4C, p->collision[0] | (p->collision[1] << 8));
    } else {
        p->timer = rd16(ai + 0x10);
        p->angle = rd16(ai + 0x12);
        p->cooldown = rd16(ai + 0x14);
        p->collision[0] = psx_mod_read_byte(m + 0x4C);
        p->collision[1] = psx_mod_read_byte(m + 0x4D);
    }
}

/* Native states 1, 6 and 2 attach to THIS Spyro or aim with THIS camera.
 * Keep a remote carry stationary between updates. The shooter supplies
 * state 3 after the native code has calculated the launch vector. */
static int hockey_held(unsigned state) {
    return state == 1 || state == 6 || state == 2;
}

static void hockey_project(uint32_t m, HockeyPuck p, int held) {
    if (held) {
        p.body.pose[12] = 0;
        p.body.pose[13] = 4;
        p.timer = 120;
        p.cooldown = 0;
        memset(p.velocity, 0, sizeof p.velocity);
    }
    hockey_puck(m, &p, 1);
}

/* AI +8 and +C are local pointers to the puck and the setup copy.
 * The skater uses +1C..28 for knockback. Goalies use +28..30. */
static void hockey_rink(const HockeyLinks* l, HockeyState* s, int write) {
    for (unsigned i = 0; i < 3; ++i) {
        uint32_t ai = psx_mod_read_word(l->rink[i]);
        hockey_actor(l->rink[i], &s->rink[i], write);
        for (unsigned j = 0; j < (i == 2 ? 4u : 3u); ++j) {
            uint32_t addr = ai + (i == 2 ? 0x1C : 0x28) + 4*j;
            if (write) psx_mod_write_word(addr, s->motion[i][j]);
            else s->motion[i][j] = psx_mod_read_word(addr);
        }
        if (i < 2) {
            if (write) {
                psx_mod_write_byte(ai + 0x35, i ? s->us : s->them);
                psx_mod_write_byte(ai + 0x36, s->goal[i]);
            } else s->goal[i] = psx_mod_read_byte(ai + 0x36);
        }
    }
}

/* The guidebook merges per-level bits, but the live coach branches on
 * +49 before StartDialog. Only advance an idle coach, never a conversation
 * or the local goal/reward sequence. */
static unsigned hockey_stage(void) {
    unsigned bits = psx_mod_read_byte(W_LEVEL_ORBS + 3) & 3;
    return bits & 2 ? 7 : bits & 1 ? 4 : 0;
}

static void hockey_progress(void) {
    unsigned stage = hockey_stage();
    if (!stage) return;
    uint32_t coach = hockey_coach();
    if (!coach || psx_mod_read_byte(coach + 0x48)) return;
    unsigned phase = psx_mod_read_byte(coach + 0x49);
    if (phase == 2 || phase == 5) return;
    if (phase < stage) psx_mod_write_byte(coach + 0x49, stage);

    /* StartDialog selects the prompt from AI +2 independently of phase.
     * Advance stale practice prompts to the versus invitation. Keep local
     * retry lines, the talk queue and the current answer untouched. */
    uint32_t ai = psx_mod_read_word(coach);
    unsigned prompt = psx_mod_read_byte(ai + 2);
    if (psx_mod_read_byte(ai + 3) == 17) {
        if (stage == 7 && prompt != 14)
            psx_mod_write_byte(ai + 2, 14);
        else if (stage == 4 && (prompt < 7 || prompt == 16))
            psx_mod_write_byte(ai + 2, 11);
    }
    unsigned bits = psx_mod_read_byte(W_LEVEL_ORBS + 3) & 3;
    /* StartDialog checks both challenge completion and reward collection. */
    const uint32_t flags[] = { 0x80067148u, 0x80066FF0u };
    for (unsigned i = 0; i < 2; ++i) {
        uint8_t old = psx_mod_read_byte(flags[i]);
        if ((old & bits) != bits) psx_mod_write_byte(flags[i], old | bits);
    }
}

static int hockey_free_rink(const HockeyLinks* l) {
    return hockey_stage() == 7 && psx_mod_read_byte(l->coach + 0x49) == 7 &&
           !psx_mod_read_word(HK_MODE);
}

static void hockey_end(void) {
    hk.shooter = hk.offer_until = hk.lost = hk.quit = 0;
    if (hockey_remote && !hockey_practice) {
        HockeyLinks l;
        if (hockey_links(&l)) {
            hockey_rink(&l, &hk.idle, 1);
            hockey_puck(l.puck, &hk.idle.frame.puck, 1);
            if (psx_mod_read_word(W_SPYRO_ADDR + 0x16C) == l.puck)
                psx_mod_write_word(W_SPYRO_ADDR + 0x20C, 0x10000200);
        }
        psx_mod_write_word(HK_MODE, 0);
    }
    hockey_practice = hockey_remote = hk.owner = hk.carrier = hk.claim = hk.retries = 0;
}

static int hockey_near(const Player* p, uint32_t coach) {
    return dist2(p, rd(coach + 12), rd(coach + 16), rd(coach + 20)) < 30000LL * 30000;
}

/* The height at 0x8007A7BC. The coach cancels the match of a player who
 * drops more than 256 below it. */
static int32_t hockey_floor(const HockeyLinks* l) {
    uint32_t p = psx_mod_read_word(psx_mod_read_word(l->rink[0]) + 0xC);
    if (in_ram(p)) p = psx_mod_read_word(p);
    return (in_ram(p) ? rd(p) : rd(l->rink[0] + 20)) + 0x164;
}

/* At the rink, coach included. The far goal is 32300 away from the coach. */
static int hockey_on_ice(const Player* p, const HockeyLinks* l) {
    const int64_t dx = (int64_t)p->x - rd(l->coach + 12), dy = (int64_t)p->y - rd(l->coach + 16);
    const int64_t dz = (int64_t)p->z - hockey_floor(l);
    return dz >= -200 && dz <= 2000 && dx * dx + dy * dy < 40000LL * 40000;
}

static int hockey_ice_others(const HockeyLinks* l, const Player* others, int n, unsigned owner) {
    int count = 0;
    for (int i = 0; i < n; ++i) count += (unsigned)others[i].slot + 1 != owner && hockey_on_ice(&others[i], l);
    return count;
}

/* The level is being loaded again under us. The native match is over here;
 * someone at the rink goes on with it and we follow like anyone else. */
void hockey_reload(void) {
    if (hk.owner == (unsigned)spyro_mp_net_my_slot() + 1 && !hockey_remote) hockey_reset();
}

/* Whether the owner died, left the level or left the room. A pause or a
 * dialogue only delays its messages. */
static int hockey_owner_gone(int* paused) {
    SpyroMpPeer peers[SPYRO_MP_MAX_PLAYERS];
    const int n = spyro_mp_net_peers(peers, SPYRO_MP_MAX_PLAYERS);
    *paused = 0;
    if (hk.quit) return 1;
    for (int i = 0; i < n; ++i) {
        if ((unsigned)peers[i].slot + 1 != hk.owner) continue;
        *paused = peers[i].cur.game_state == 4;
        return peers[i].cur.level != W_COLOSSUS || peers[i].cur.game_state == 3;
    }
    return 1;
}

/* Take the match over from its last known state. As when a scorer takes it,
 * the native coach runs it from here. Returns 1 while the match can go on. */
static int hockey_adopt(const HockeyLinks* l, const Player* me, const Player* others, int n) {
    HockeyState* s = &hk.last_state;
    const unsigned self = me->slot + 1;
    if (hockey_practice || !s->mode || s->mode > 2 || s->frame.match != hk.match || s->them >= 5 ||
        (s->mode == 1 && !s->clock) || hockey_stage() >= (s->mode == 1 ? 4u : 7u)) return 0;
    if (!hk.lost) hk.lost = g_frame;
    const unsigned waited = g_frame - hk.lost;
    /* Goals move and film whoever runs the match, so it has to be a player at the rink. */
    if (!hockey_on_ice(me, l)) return waited < 180 && hockey_ice_others(l, others, n, hk.owner);
    for (int i = 0; i < n; ++i)
        if ((unsigned)others[i].slot + 1 != hk.owner && others[i].slot < me->slot &&
            hockey_on_ice(&others[i], l) && waited < 90) return 1;
    if (psx_mod_read_byte(l->coach + 0x48)) return waited < 180;
    /* A goal whose sequence did not finish has already been counted. Our
     * coach plays the sequence, which also puts everything back in place. */
    for (unsigned i = 0; i < 2; ++i) if (s->goal[i]) s->goal[i] = 1;
    hockey_rink(l, s, 1);
    if (!hockey_held(psx_mod_read_byte(l->puck + 0x48))) {
        const int held = hockey_held(s->frame.puck.body.pose[12]) || s->frame.carrier;
        hockey_project(l->puck, s->frame.puck, held);
        hk.carrier = s->frame.carrier && s->frame.carrier != hk.owner && s->frame.carrier != self ? s->frame.carrier : 0;
    } else hk.carrier = 0;
    psx_mod_write_word(HK_MODE, s->mode);
    psx_mod_write_word(HK_US, s->us);
    psx_mod_write_word(HK_THEM, s->them);
    psx_mod_write_word(HK_CLOCK, s->clock);
    psx_mod_write_word(psx_mod_read_word(l->coach) + 0x6C, s->clock);
    psx_mod_write_byte(l->coach + 0x49, s->mode == 1 ? 2 : 5);
    hockey_remote = hk.claim = hk.retries = hk.shooter = hk.offer_until = hk.lost = hk.quit = 0;
    hk.owner = self;
    hk.touch = g_frame;
    hk.end_retries = 6;
    ++hk.turn;
    memset(hk.input, 0, sizeof hk.input);
    return 1;
}

void hockey_receive(const uint8_t* msg, int len, int from, const Player* me,
                           const Player* others, int n) {
    HockeyLinks l;
    if (!me || (unsigned)from >= SPYRO_MP_MAX_PLAYERS ||
        !find_player(from, me, others, n) || !hockey_links(&l)) return;
    HockeyState s = {0};
    if (len != sizeof s && len != sizeof s.frame) return;
    memcpy(&s, msg, len);
    HockeyInput* f = &s.frame;
    unsigned self = me->slot + 1, peer = from + 1;
    if (len == sizeof *f && f->kind == 'Q') {
        if (hockey_remote && hk.owner == peer && f->match == hk.match) hk.quit = 1;
        return;
    }
    if (len == sizeof *f) {
        if (hk.owner != self || f->owner != self || f->match != hk.match ||
            f->tick <= hk.input[from]) return;
        hk.input[from] = f->tick;
        if (f->kind == 'H') {
            uint32_t m = l.rink[2];
            if (hockey_practice || psx_mod_read_word(HK_MODE) == 2)
                psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000);
            return;
        }
        unsigned state = psx_mod_read_byte(l.puck + 0x48);
        if (hk.carrier ? hk.carrier != peer : hockey_held(state) || state == 5) return;
        if (f->kind == 'P' && hockey_held(f->puck.body.pose[12])) {
            hk.carrier = peer;
            hk.touch = g_frame;
            hockey_project(l.puck, f->puck, 1);
        } else if (f->kind == 'S' && f->puck.body.pose[12] == 3 && hk.carrier == peer) {
            hk.carrier = 0;
            hk.shooter = peer;
            hockey_project(l.puck, f->puck, 0);
        }
        return;
    }
    const int practice = s.mode == HK_PRACTICE;
    if (f->kind != 'R' || f->owner != peer || f->tick <= hk.seen[from] ||
        s.mode > HK_PRACTICE || f->carrier > SPYRO_MP_MAX_PLAYERS) return;
    if (practice) {
        if (!hockey_free_rink(&l) || s.scorer || s.round || s.clock ||
            (hk.owner && (!hockey_practice || hk.owner < peer))) return;
    } else if (hockey_practice || s.us > 5 || s.them > 5) return;
    hk.seen[from] = f->tick;
    if (s.round > 5 || s.scorer > SPYRO_MP_MAX_PLAYERS) return;
    if (!practice && hk.match == f->match && (s.round < hk.round || s.turn < hk.turn)) return;
    if (s.scorer && (!s.mode || !s.us || s.round != s.us || !s.goal[1] ||
        !hockey_remote || hk.owner != peer || hk.match != f->match || hk.round >= s.round)) return;
    if (!s.mode) {
        if (hk.owner == peer && hk.match == f->match) hockey_end();
        return;
    }
    /* Only simultaneous starters need a tie break. Once following a
     * match, a newcomer cannot displace it with a lower slot. */
    if (!practice && hk.owner && hk.owner != peer && (hockey_remote || hk.owner < peer) &&
        !(hockey_remote && hk.match == f->match && s.round > hk.round) &&
        !(hk.match == f->match && s.turn > hk.turn)) return;
    if (s.clock > 7200 || f->puck.body.pose[12] > 0x60) return;
    for (unsigned i = 0; i < 3; ++i)
        if (s.rink[i].pose[12] >= 0x63) return;
    if (hk.match != f->match || hk.owner != peer) hk.claim = hk.retries = 0;
    if (!practice && !hockey_remote) {
        if (hk.match != f->match) {
            hockey_rink(&l, &hk.idle, 0);
            hockey_puck(l.puck, &hk.idle.frame.puck, 0);
        } else if (hk.owner == self && !psx_mod_read_byte(l.coach + 0x48))
            psx_mod_write_byte(l.coach + 0x49, hockey_stage()); /* two took it over: this one yields */
    }
    hockey_practice = practice;
    hockey_remote = 1;
    hk.owner = s.scorer ? s.scorer : peer;
    hk.round = s.round;
    hk.turn = s.turn;
    hk.offer_until = hk.lost = hk.quit = 0;
    hk.last_state = s;
    hk.match = f->match;
    hk.last = g_frame;
    hk.carrier = f->carrier;
    if (!practice) {
        psx_mod_write_word(HK_MODE, s.mode);
        psx_mod_write_word(HK_US, s.us);
        psx_mod_write_word(HK_THEM, s.them);
        psx_mod_write_word(HK_CLOCK, s.clock);
    }
    hockey_rink(&l, &s, 1);
    hk.cpu_state = s.rink[2].pose[12];
    if (s.scorer == self) {
        /* Let the local coach consume the native goal latch. This also
         * selects the winning dialogue and orb without replaying a zap. */
        uint32_t ai = psx_mod_read_word(l.coach);
        hockey_project(l.puck, f->puck, 0);
        psx_mod_write_word(ai + 0x6C, s.clock);
        psx_mod_write_byte(l.coach + 0x49, s.mode == 1 ? 2 : 5);
        hockey_remote = hk.claim = hk.retries = hk.carrier = 0;
        hk.shooter = self;
        hk.end_retries = 6;
        memset(hk.input, 0, sizeof hk.input);
        return;
    }
    if (hk.carrier == self && hk.claim) hk.claim = g_frame;
    if (hk.claim && (!hk.carrier || hk.carrier == self) && g_frame - hk.claim < 30) return;
    if (hk.claim && psx_mod_read_word(W_SPYRO_ADDR + 0x16C) == l.puck)
        psx_mod_write_word(W_SPYRO_ADDR + 0x20C, 0x10000200);
    hk.claim = 0;
    if (!hk.retries) hockey_project(l.puck, f->puck, hk.carrier != 0);
}

void hockey_tick(const Player* me, const Player* others, int n) {
    HockeyLinks l;
    if (!hockey_links(&l)) return;

    if (test_mode_log() && g_frame % 30 == 0) {
        char line[256];
        snprintf(line, sizeof line, "hockey owner=%u carrier=%u mode=%u goals=%u:%u clock=%u puck=%u xyz=%d,%d,%d cpu=%u",
            hk.owner, hk.carrier, psx_mod_read_word(HK_MODE), psx_mod_read_word(HK_US),
            psx_mod_read_word(HK_THEM), psx_mod_read_word(HK_CLOCK), psx_mod_read_byte(l.puck + 0x48),
            rd(l.puck + 12), rd(l.puck + 16), rd(l.puck + 20), psx_mod_read_byte(l.rink[2] + 0x48));
        test_log_line(line);
    }
    /* A player who comes back counts its messages from the start again. */
    for (unsigned slot = 0; slot < SPYRO_MP_MAX_PLAYERS; ++slot)
        if (!find_player(slot, me, others, n) && g_frame - hk.last > 5) hk.seen[slot] = 0;
    unsigned self = me->slot + 1;
    unsigned state = psx_mod_read_byte(l.puck + 0x48);
    unsigned mode = psx_mod_read_word(HK_MODE);
    unsigned phase = psx_mod_read_byte(l.coach + 0x49);
    /* Free practice has no starter. Only publish from the vicinity of
     * the ice. Concurrent publishers converge on the lowest active slot.
     * A spectator can take over without restoring the pre-match rink. */
    const int practice = n && hockey_free_rink(&l);
    const int nearby = practice && hockey_near(me, l.coach);
    if (hockey_practice && (!practice || (!hockey_remote && !nearby) ||
        (hockey_remote && (g_frame - hk.last > 60 || !find_player(hk.owner - 1, me, others, n)))))
        hockey_end();
    if (hockey_remote) {
        if (hk.offer_until && g_frame < hk.offer_until) {
            spyro_mp_net_send_msg(&hk.offer, sizeof hk.offer);
            return;
        }
        int paused = 0;
        if (hockey_owner_gone(&paused)) {
            if (hk.lost || hk.quit || g_frame - hk.last > 5) {
                if (!hockey_adopt(&l, me, others, n)) { hockey_end(); return; }
                if (hockey_remote) return;
                goto run;
            }
        } else if (g_frame - hk.last > (paused ? 1200u : 180u)) { hockey_end(); return; }
        HockeyInput f = { 'K', 'P', hk.owner, self, hk.match, g_frame, {0} };
        if (hk.cpu_state != 9 && psx_mod_read_byte(l.rink[2] + 0x48) == 9 && g_frame - hk.hit > 30) {
            hk.hit = g_frame;
            f.kind = 'H';
            spyro_mp_net_send_msg(&f, sizeof f);
            return;
        }
        if (hockey_held(state)) {
            hk.retries = 0;
            if (!hk.claim) hk.claim = g_frame;
            hockey_puck(l.puck, &f.puck, 0);
            spyro_mp_net_send_msg(&f, sizeof f);
        } else if (hk.claim) {
            hk.claim = 0;
            if (state == 3) {
                f.kind = 'S';
                hockey_puck(l.puck, &f.puck, 0);
                hk.shot = f;
                hk.retries = 6;
            }
        }
        if (hk.retries) {
            spyro_mp_net_send_msg(&hk.shot, sizeof hk.shot);
            --hk.retries;
        }
        return;
    }
run:
    state = psx_mod_read_byte(l.puck + 0x48);
    mode = psx_mod_read_word(HK_MODE);
    phase = psx_mod_read_byte(l.coach + 0x49);
    if (nearby && !hk.owner && !psx_mod_read_byte(l.coach + 0x48))
        hockey_practice = 1;
    int active = hockey_practice || (phase == 2 && mode == 1) || (phase == 5 && mode == 2);
    /* We left the ice or fell, and the coach called our match off. Whoever is
     * still playing goes on with it. */
    if (!active && hk.owner == self && !hk.quits && !mode && (phase == 3 || phase == 6) &&
        !hockey_on_ice(me, &l) && hockey_ice_others(&l, others, n, self)) {
        hk.owner = hk.carrier = hk.shooter = 0;
        hk.quits = 10;
        hk.left = g_frame;
    }
    if (hk.quits) {
        const HockeyInput f = { 'K', 'Q', self, 0, hk.match, g_frame, {0} };
        spyro_mp_net_send_msg(&f, sizeof f);
        --hk.quits;
        return;
    }
    if (!active && !hk.owner) {
        if (!mode && g_frame - hk.left > 90 && !psx_mod_read_byte(l.coach + 0x48)) {
            hockey_rink(&l, &hk.idle, 0);
            hockey_puck(l.puck, &hk.idle.frame.puck, 0);
        }
        return;
    }
    if (!hk.owner) {
        hk.owner = self;
        hk.match = g_frame;
        hk.round = hk.shooter = hk.turn = 0;
        memset(hk.input, 0, sizeof hk.input);
    }
    if (hk.carrier && g_frame - hk.touch > 45) hk.carrier = 0;
    HockeyState s = { .frame = { 'K', 'R', self, hockey_held(state) ? self : hk.carrier, hk.match, g_frame } };
    s.round = hk.round;
    s.turn = hk.turn;
    if (active) {
        s.mode = hockey_practice ? HK_PRACTICE : mode;
        /* Practice counters continue past five. Keep them on the goalies
         * without starting a challenge, camera handoff or reward. */
        s.us = hockey_practice ? psx_mod_read_byte(psx_mod_read_word(l.rink[1]) + 0x35)
                               : psx_mod_read_word(HK_US);
        s.them = hockey_practice ? psx_mod_read_byte(psx_mod_read_word(l.rink[0]) + 0x35)
                                 : mode == 2 ? psx_mod_read_word(HK_THEM) : 0;
        s.clock = mode == 1 ? psx_mod_read_word(HK_CLOCK) : 0;
        hockey_rink(&l, &s, 0);
        hk.end_retries = 6;
        hockey_puck(l.puck, &s.frame.puck, 0);
        if (hockey_held(state) || state == 5 || (state >= 0x5F && !s.goal[1])) hk.shooter = 0;
        /* The goalie updates after the coach. Transfer the one outstanding
         * goal before the next coach tick starts the camera. Repeat the
         * same snapshot until a newer round arrives from the scorer. */
        if (!hockey_practice && s.goal[1] == 1 && s.us > hk.round && hk.shooter && hk.shooter != self &&
            find_player(hk.shooter - 1, me, others, n) && !psx_mod_read_byte(l.coach + 0x48)) {
            s.round = hk.round = s.us;
            s.scorer = hk.owner = hk.shooter;
            hk.offer = hk.last_state = s;
            hk.offer_until = g_frame + 60;
            hk.last = g_frame;
            hk.shooter = 0;
            hockey_remote = 1;
            psx_mod_write_byte(l.coach + 0x49, hockey_stage());
        }
    }
    spyro_mp_net_send_msg(&s, sizeof s);
    if (!active && --hk.end_retries == 0) hockey_end();
}

void hockey_late_tick(void) {
    if (!hk.owner || hockey_remote) hockey_progress();
}

/* Someone else has the match: the coach does not offer another one. */
int hockey_coach_busy(uint32_t npc) { return hockey_remote && !hockey_practice && npc == g_base + 19 * W_MOBY; }
