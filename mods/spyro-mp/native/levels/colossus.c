/* Colossus. The Yeti's fight, the professor's statues and the hockey match
 * (colossus_hockey.c). */
#include "colossus.h"

#define W_PROFESSOR 24
#define W_PROFESSOR_TYPE 0x193u
#define W_STATUE_TYPE 0x1E4u
#define W_STATUE_GHOST 71
#define W_STATUE_ALL 0x3FFu
#define W_STATUE_HUD 0x80067088u
#define W_COLOSSUS_MODE 0x80066F30u
#define W_YETI_TYPE   0x11Au
#define W_YETI_DEFEATED 0x80066F44u
#define W_YETI_TERRAIN 2u
#define W_BULL        0x118u  /* +0x08 = 0 while it squashes Spyro */

static uint8_t s_yeti_finished, s_yeti_playing;
static unsigned s_yeti_remote_until;
static struct {
    uint16_t mask;
    uint8_t started, rank, finisher;
    unsigned completed_at;
} s_statues;
/* Each statue contributes once, even when two players flame it on the
 * same tick. The professor and the flying spirit never travel as mobys. */
static const uint8_t statue_indices[] = {25,26,27,28,29,72,73,74,75,76};

static uint32_t professor_ai(void) {
    if (g_level != W_COLOSSUS || g_count <= 76 || !g_base) return 0;
    uint32_t m = g_base + W_PROFESSOR * W_MOBY, ai = psx_mod_read_word(m);
    if (moby_type(m) != W_PROFESSOR_TYPE || !in_ram(ai) || !in_ram(ai + 0x43) ||
        psx_mod_read_word(ai + 0x38) != W_STATUE_GHOST ||
        moby_type(g_base + W_STATUE_GHOST * W_MOBY) != 0x23) return 0;
    return ai;
}

/* Rank is the number of distinct burns known at the moment of a local
 * contribution. Concurrent final hits converge on the lower slot. */
static void statue_vote(unsigned rank, unsigned slot) {
    if (rank > s_statues.rank || (rank == s_statues.rank && slot < s_statues.finisher)) {
        s_statues.rank = rank;
        s_statues.finisher = slot;
    }
}

static void statue_send(void) {
    if (!s_statues.started || (psx_mod_read_byte(W_LEVEL_ORBS + 3) & 4)) return;
    uint8_t msg[12] = {'V', W_COLOSSUS, s_statues.mask, s_statues.mask >> 8,
                       s_statues.rank, s_statues.finisher};
    memcpy(msg + 8, &g_base, 4);
    spyro_mp_net_send_msg(msg, sizeof msg);
}

static void statue_receive(const uint8_t* msg) {
    uint32_t base;
    memcpy(&base, msg + 8, 4);
    unsigned mask = msg[2] | ((unsigned)msg[3] << 8);
    if (g_level != W_COLOSSUS || msg[1] != W_COLOSSUS || base != g_base ||
        mask > W_STATUE_ALL || msg[4] > popcount16(mask) ||
        msg[5] >= SPYRO_MP_MAX_PLAYERS || (!!msg[4] != !!mask)) return;
    s_statues.started = 1;
    s_statues.mask |= mask;
    statue_vote(msg[4], msg[5]);
}

static void statue_tick(unsigned slot, int sample) {
    uint32_t ai = professor_ai();
    if (!ai) return;
    uint32_t m = g_base + W_PROFESSOR * W_MOBY;
    unsigned phase = psx_mod_read_byte(m + 0x49), state = psx_mod_read_byte(m + 0x48);
    const int awarded = psx_mod_read_byte(W_LEVEL_ORBS + 3) & 4;
    if (sample) {
        /* Observe native hits before draining packets. A remote projection
         * already has its bit, so it can never become our contribution. */
        if (!phase || awarded) return;
        unsigned before = s_statues.mask, started = s_statues.started;
        s_statues.started = 1;
        for (unsigned j = 0; j < sizeof statue_indices; ++j) {
            uint32_t a = g_base + statue_indices[j] * W_MOBY;
            if (moby_type(a) == W_STATUE_TYPE && psx_mod_read_byte(a + 0x49) == 1)
                s_statues.mask |= 1u << j;
        }
        if (s_statues.mask != before)
            statue_vote(popcount16(s_statues.mask), slot);
        if (!started || before != s_statues.mask) statue_send();
        return;
    }
    if (!s_statues.started && !awarded) return;
    unsigned mask = awarded ? W_STATUE_ALL : s_statues.mask;
    unsigned count = popcount16(mask);
    unsigned prior = rd16(ai + 0x3C);
    if (count != prior) wr16(ai + 0x3C, count);
    for (unsigned j = 0; j < sizeof statue_indices; ++j) {
        if (!(mask & (1u << j))) continue;
        uint32_t a = g_base + statue_indices[j] * W_MOBY, p = psx_mod_read_word(a);
        if (moby_type(a) != W_STATUE_TYPE || !in_ram(p) || !in_ram(p + 11) ||
            psx_mod_read_word(p + 4) != W_PROFESSOR || psx_mod_read_byte(a + 0x49) == 1) continue;
        /* Replay just the colour fade. Injecting a hit here would increment
         * the counter again and launch the shared spirit on this client. */
        psx_mod_write_byte(a + 0x49, 1);
        wr16(p, 90);
        psx_mod_write_byte(a + 0x48, 3);
    }
    unsigned mode = psx_mod_read_word(W_COLOSSUS_MODE);
    if (awarded) {
        if (mode == 3) psx_mod_write_word(W_COLOSSUS_MODE, 0);
        if (!state && phase != 0x82) {
            psx_mod_write_byte(m + 0x49, 0x82);
            psx_mod_write_byte(ai + 2, 4);
            psx_mod_write_byte(0x80067148u, psx_mod_read_byte(0x80067148u) | 4);
            psx_mod_write_byte(0x80066FF0u, psx_mod_read_byte(0x80066FF0u) | 4);
        }
        return;
    }
    if (!phase) {
        /* Enable the flame test without starting states 20/21 or the zap. */
        psx_mod_write_byte(m + 0x49, 1);
        psx_mod_write_byte(g_base + W_STATUE_GHOST * W_MOBY + 0x49, 1);
    }
    if (mask == W_STATUE_ALL) {
        if (!s_statues.completed_at) {
            s_statues.completed_at = g_frame;
            wr16(ai + 0x40, 120);
        }
        /* The native completion check precedes the state dispatch, even
         * when the original speaker is still in the introduction. */
        if (phase != 0x82 && slot != s_statues.finisher) psx_mod_write_byte(m + 0x49, 1);
        else if (!state && phase != 0x82) psx_mod_write_byte(m + 0x49, 0x80);
    }
    if (!mode && state != 20 && state != 21) psx_mod_write_word(W_COLOSSUS_MODE, 3);
    if (!mode || mode == 3) psx_mod_write_word(W_STATUE_HUD, count);
    if (test_mode_log() && (prior != count || g_frame % 60 == 0)) {
        char line[160];
        snprintf(line, sizeof line, "statues mask=%03x count=%u native=%u state=%u phase=%u finisher=%u",
                 mask, count, prior, state, phase, s_statues.finisher);
        test_log_line(line);
    }
}

static void sync_yeti_progress(void) {
    if (g_level != W_COLOSSUS) return;
    if (psx_mod_read_byte(W_YETI_DEFEATED) == 1) s_yeti_finished = 1;
    else if (s_yeti_finished) psx_mod_write_byte(W_YETI_DEFEATED, 1);
    uint32_t m = g_base + 16 * W_MOBY;
    unsigned state = g_count > 16 && moby_type(m) == W_YETI_TYPE ? psx_mod_read_byte(m + 0x48) : 0;
    s_yeti_playing = !s_yeti_finished && ((state >= 1 && state <= 5) || state == 0x61 || state == 0x62);
}

static void colossus_forget(void) {
    s_yeti_finished = s_yeti_playing = s_yeti_remote_until = 0;
    memset(&s_statues, 0, sizeof s_statues);
}

static void colossus_leave(unsigned why) {
    if (why & (LEFT_ROOM | LEFT_LEVEL)) colossus_forget();
}

static void colossus_scan_actor(int i, uint32_t m, uint32_t ai, uint32_t type, uint32_t len) {
    (void)m;
    if (i == W_PROFESSOR && type == W_PROFESSOR_TYPE && len >= 0x44) mark_local_links(i, ai, 0x38, 0x38);
    if (type == W_YETI_TYPE && len >= 0x30) mark_local_links(i, ai, 0x24, 0x2C);
    if (type == W_COLOSSUS_MONK && len >= 0x68 && psx_mod_read_byte(ai) == 5) mark_local_links(i, ai, 0x5C, 0x64);
}

/* The hockey goalie and opponent each spawn a setup copy. */
static void colossus_scan_spawned(int i) {
    const uint8_t parent = psx_mod_read_byte(g_base + (uint32_t)i * W_MOBY + 0x3A);
    if (parent < g_count && (g_setup_type[i] == W_HOCKEY_GOALIE || g_setup_type[i] == W_HOCKEY_OPPONENT))
        g_local_actor[i] = g_local_actor[parent];
}

static void colossus_suspended(const Frame* f, int same) {
    (void)f;
    if (!same) hockey_reset();
}

static int colossus_local(int i, uint32_t type) {
    return type == W_YETI_TYPE || type == W_HOCKEY_PUCK || type == W_STATUE_TYPE || type == W_PROFESSOR_TYPE ||
           i == W_STATUE_GHOST;
}

/* The initial drop plays on both clients. A completed room also calls
 * TerrainAnimFlags before setting frame 38, so ignore that effect. */
static int colossus_local_anim(uint32_t id) { return id == W_YETI_TERRAIN && psx_mod_read_byte(W_YETI_DEFEATED) == 1; }

static int colossus_awarded(void) { return psx_mod_read_byte(W_LEVEL_ORBS + 3) & 7; }

static void colossus_send_events(void) { send_event_bits((uint8_t)(s_yeti_finished | (s_yeti_playing << 1))); }

static void colossus_take_events(uint8_t bits) {
    s_yeti_finished |= bits & 1u;
    if (bits & 2) s_yeti_remote_until = g_frame + 90;
}

static void colossus_sample(const Tick* t) {
    statue_tick((unsigned)t->me->slot, 1);
    hockey_tick(t->me, t->others, t->n_others);
}

static int colossus_receive(const Packet* p) {
    const Tick* t = p->tick;
    if (p->len == 12 && p->msg[0] == 'V') statue_receive(p->msg);
    else if (p->msg[0] == 'K')
        hockey_receive(p->msg, p->len, p->from, t ? t->me : NULL, t ? t->others : NULL, t ? t->n_others : 0);
    else return 0;
    return 1;
}

static void colossus_late_tick(const Tick* t) {
    statue_tick((unsigned)t->me->slot, 0);
    if (t->n_peers && g_frame % 30 == 0) statue_send();
    hockey_late_tick();
    const uint8_t finished = s_yeti_finished, playing = s_yeti_playing;
    sync_yeti_progress();
    if (t->n_others && (s_yeti_finished != finished || s_yeti_playing != playing ||
        (s_yeti_playing && g_frame % 15 == 0))) send_level_events();
}

static int colossus_moby_word(const Snapshot* s, uint32_t off, uint32_t* word) {
    /* Both hold the local Spyro down from any distance while these last. */
    return s->type != W_BULL || off != 0x08 || *word;
}

/* The Yeti's idle script checks the defeated flag before its local room
 * trigger. It restores the rock, terrain and actors via the native branch
 * at 0x80081CA4 without requesting a camera or moving the local Spyro. */
/* Only suppress the room trigger while another player is watching. The
 * original drop plays through terrain sync and the defeated branch seats
 * the rock at frame 38. Expire the claim if that player leaves. */
static int colossus_area_check(CPUState* cpu) {
    if (cpu->ra != 0x80081E88u || !g_base || g_frame >= s_yeti_remote_until || cpu->a0 != W_SPYRO_ADDR ||
        psx_mod_read_word(W_LEVEL_ADDR) != W_COLOSSUS) return 0;
    cpu->v0 = 0;
    return 1;
}

static int colossus_talk_check(CPUState* cpu) {
    const uint32_t npc = cpu->a0;
    const int professor = npc == g_base + W_PROFESSOR * W_MOBY &&
        s_statues.completed_at && g_frame - s_statues.completed_at < 600 &&
        s_statues.finisher != spyro_mp_net_my_slot() && !(psx_mod_read_byte(W_LEVEL_ORBS + 3) & 4);
    if (!professor && !hockey_coach_busy(npc)) return 0;
    cpu->v0 = 0;
    return 1;
}

const LevelModule colossus_level = {
    .id = W_COLOSSUS,
    .shares_items = 1,
    .load = hockey_reset,
    .scan_actor = colossus_scan_actor,
    .scan_spawned = colossus_scan_spawned,
    .reload = hockey_reload,
    .leave = colossus_leave,
    .reset = colossus_forget,
    .suspended = colossus_suspended,
    .sample = colossus_sample,
    .receive = colossus_receive,
    .late_tick = colossus_late_tick,
    .send_events = colossus_send_events,
    .take_events = colossus_take_events,
    .awarded = colossus_awarded,
    .local_actor = colossus_local,
    .local_anim = colossus_local_anim,
    .moby_word = colossus_moby_word,
    .on_area_check = colossus_area_check,
    .on_talk_check = colossus_talk_check,
};
