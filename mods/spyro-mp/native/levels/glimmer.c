/* Glimmer. The mole's challenge runs on every client and only its progress is shared. */
#include "../world/level.h"

#define W_GLIMMER_ZOE 0x110u
#define W_GLIMMER_CUTTER 0x1CCu
#define W_GLIMMER_LAMP 0x21Cu
#define W_GLIMMER_LAMP_LIGHT 0x22Cu
#define W_GLIMMER_GEM_ORBIT 0x230u
#define W_GLIMMER_GEM_PARTICLE 0x231u
#define W_GLIMMER_LAMP_TIMER 0x40Bu
#define W_GLIMMER_BIG_GEM 0x40Cu
#define W_GLIMMER_LIZARD 0x22Fu
#define W_GLIMMER_LIZARD_MARKER 0x23Eu
#define W_GLIMMER_MOLE_INDEX 37u
#define W_GLIMMER_STEPS      6u
/* The mole code reads and writes its AI up to +0x56 (u16), so its block is at
 * least 0x58 bytes. scan() can give it 0 (it is the last block of the fixed
 * array), so the snapshot uses this fixed size. */
#define W_GLIMMER_AI_BYTES   0x58u
#define W_GLIMMER_HELD_ROCK  0x8006A15Cu
#define W_GLIMMER_CONTEXT    0x80066F30u
#define W_GLIMMER_HUD        0x80066FECu

/* openpete.log line for the Glimmer sync, only when the text for this key
 * changed: leaves evidence of an owner test without environment variables. */
enum { GN_SEND, GN_NOSEND, GN_RECV, GN_APPLY, GN_KEYS };

/* Glimmer's mole challenge runs locally on every client; only its progress
 * (lizard step + route waypoint) is shared, by snapshot. */
static struct {
    uint8_t  finished;            /* someone reached step 6 */
    uint8_t  winner;              /* we reached step 6 natively */
    uint8_t  last_step;
    uint8_t  last_state;          /* settle tracking */
    int32_t  last_x, last_y, last_z;
    uint16_t last_wp;
    uint16_t still_frames;
    int walker;                 /* slot + 1 of whoever leads the walk that we copy */
} s_glimmer;

static uint32_t glimmer_mole(void) {
    if (g_level != W_GLIMMER || !g_base || g_count <= (int)W_GLIMMER_MOLE_INDEX) return 0;
    const uint32_t m = g_base + W_GLIMMER_MOLE_INDEX * W_MOBY;
    if (moby_type(m) != W_GLIMMER_MOLE || gone_byte(m)) return 0;
    return m;
}

static uint32_t glimmer_lizard(uint32_t ai, uint32_t step) {
    if (step >= W_GLIMMER_STEPS) return 0;
    const uint32_t idx = psx_mod_read_word(ai + 0x38 + 4 * step);
    if (idx >= (uint32_t)g_count) return 0;
    const uint32_t m = g_base + idx * W_MOBY;
    return moby_type(m) == W_GLIMMER_LIZARD ? m : 0;
}

/* The mole's rock, or 0: it is spawned locally, so validate before use. */
static uint32_t glimmer_rock(uint32_t ai, uint32_t mole) {
    (void)mole;
    const uint32_t r = psx_mod_read_word(ai + 0x34);
    const uint32_t first = g_base + (uint32_t)g_count * W_MOBY;
    if (!in_ram(r) || r < first || (r - g_base) % W_MOBY || (r - g_base) / W_MOBY >= W_MAX_MOBYS) return 0;
    if (gone_byte(r) || moby_type(r) != W_GLIMMER_ROCK || psx_mod_read_byte(r + 0x3A) != W_GLIMMER_MOLE_INDEX) return 0;
    return r;
}

static uint16_t glimmer_waypoint(uint32_t ai) {
    const uint32_t route = psx_mod_read_word(ai + 0x30);
    return in_ram(route) ? rd16(route + 2) : 0;
}

static uint32_t glimmer_progress(uint32_t ai) {
    return ((uint32_t)psx_mod_read_byte(ai + 0x50) << 16) | glimmer_waypoint(ai);
}

static void glimmer_note(int key, const char* fmt, ...) {
    static char last[GN_KEYS][256];
    char line[256];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof line, fmt, ap);
    va_end(ap);
    if (!g_self || !strcmp(last[key], line)) return;
    memcpy(last[key], line, sizeof line);
    g_mp_api->log(g_self, OP_MOD_LOG_INFO, "%s", line);
}

/* Kills a lizard without native effects (despawn_local skips local actors). */
static void glimmer_remove_lizard(int index) {
    if (index < 0 || index >= g_count) return;
    const uint32_t m = g_base + (uint32_t)index * W_MOBY;
    if (gone_byte(m)) return;
    const int16_t bucket = (int16_t)(psx_mod_read_word(m + 0x34) & 0xFFFF);
    if (bucket >= 0) unlink_bucket(m, bucket);
    mark_collected(index);
    psx_mod_write_byte(m + 0x48, (uint8_t)W_DESPAWNED);
}

static void glimmer_send_finished(void) {
    if (!s_glimmer.winner || g_level != W_GLIMMER || g_frame % 30) return;
    uint8_t msg[6] = { W_GLIMMER_MSG, 2, 0, 0 };
    memcpy(msg + 4, &g_level, 2);
    if (spyro_mp_net_send_msg(msg, sizeof msg)) glimmer_note(GN_SEND, "glimmer: finished sent");
}

/* Snapshot / walk payload: header, moby, AI. The rock pointer (AI +0x34) and
 * the teleport timer (AI +0x56) never travel. Returns the length. */
static int glimmer_build(uint8_t* msg, uint8_t kind, uint32_t mole, uint32_t ai) {
    int n = 0;
    msg[n++] = W_GLIMMER_MSG; msg[n++] = kind; msg[n++] = psx_mod_read_byte(ai + 0x50); msg[n++] = 0;
    put16(msg, &n, g_level); put16(msg, &n, glimmer_waypoint(ai));
    put16(msg, &n, (uint16_t)W_GLIMMER_AI_BYTES); put16(msg, &n, 0);
    for (uint32_t off = 0; off < W_MOBY; off += 4) put32(msg, &n, psx_mod_read_word(mole + off));
    for (uint32_t off = 0; off < W_GLIMMER_AI_BYTES; off += 4) put32(msg, &n, psx_mod_read_word(ai + off));
    /* moby +0x34 is left as is: its low half is our bucket (the receiver
     * never copies it), its high half is the type the receiver checks. */
    memset(msg + 12 + W_MOBY + 0x34, 0, 4);        /* AI +0x34: rock pointer */
    memset(msg + 12 + W_MOBY + 0x56, 0, 2);        /* AI +0x56: relocation timer */
    return n;
}

static void tick_glimmer(const Player* me, const Player* others, int n_others) {
    const uint32_t mole = glimmer_mole();
    if (!mole) return;
    const uint32_t ai = psx_mod_read_word(mole);
    if (!in_ram(ai)) return;
    const uint8_t step = psx_mod_read_byte(ai + 0x50);
    const uint8_t state = psx_mod_read_byte(mole + 0x48);
    const uint16_t wp = glimmer_waypoint(ai);
    const int32_t x = rd(mole + 0x0C), y = rd(mole + 0x10), z = rd(mole + 0x14);
    const uint32_t rock = glimmer_rock(ai, mole);
    if (state == s_glimmer.last_state && x == s_glimmer.last_x && y == s_glimmer.last_y &&
        z == s_glimmer.last_z && wp == s_glimmer.last_wp) {
        if (s_glimmer.still_frames < 0xFFFFu) ++s_glimmer.still_frames;
    } else {
        s_glimmer.last_state = state; s_glimmer.last_x = x; s_glimmer.last_y = y;
        s_glimmer.last_z = z; s_glimmer.last_wp = wp; s_glimmer.still_frames = 0;
    }
    /* a native hit of the sixth lizard: this client wins */
    if (step >= W_GLIMMER_STEPS && s_glimmer.last_step > 0 && s_glimmer.last_step < W_GLIMMER_STEPS &&
        !s_glimmer.finished) {
        s_glimmer.finished = 1;
        s_glimmer.winner = 1;
        if (test_mode_log()) test_log_line("glimmer won");
    }
    if (state != 2 && state != 21) s_glimmer.walker = 0;
    s_glimmer.last_step = step;
    glimmer_send_finished();
    if (test_mode_log() && g_frame % 60 == 0) {
        char line[240];
        snprintf(line, sizeof line, "glimmer mole state=%u anim=%u step=%u wp=%u timer=%u rock=%d hud=%u ctx=%u still=%u ai_len_scan=%u held=%u",
                 state, psx_mod_read_byte(mole + 0x3D), step, wp, rd16(ai + 0x56),
                 rock ? (int)((rock - g_base) / W_MOBY) : -1, psx_mod_read_word(W_GLIMMER_HUD),
                 psx_mod_read_word(W_GLIMMER_CONTEXT), s_glimmer.still_frames,
                 (unsigned)g_ai_len[W_GLIMMER_MOLE_INDEX], psx_mod_read_word(W_GLIMMER_HELD_ROCK));
        test_log_line(line);
    }
    /* The walk (and the wait at an intermediate stop) is copied like an enemy:
     * the closest player owns the mole and the others overwrite theirs. */
    if (!s_glimmer.finished && step >= 1 && step <= 5 && (state == 2 || state == 21) &&
        (!s_glimmer.walker || we_own(me, others, n_others, x, y, z))) {   /* or it walks here after our own talk */
        if (g_frame % W_EVERY) return;
        uint8_t wmsg[12 + W_MOBY + W_GLIMMER_AI_BYTES];
        const int wn = glimmer_build(wmsg, 3, mole, ai);
        if (spyro_mp_net_send_msg(wmsg, wn))
            glimmer_note(GN_SEND, "glimmer: walk sent step=%u wp=%u state=%u", step, wp, state);
        return;
    }
    /* At a stop the mole normally has its rock offered on the ground. The
     * snapshot sends AI +0x34 = 0 (native "no rock"), and the receiver
     * creates its own rock, so the rock never blocks a send. */
    const char* why = s_glimmer.finished ? "finished" :
                      (step < 1 || step > 5) ? "step" :
                      s_glimmer.still_frames < 60 ? "still" :
                      !(state == 0 || state == 2 || state == 21) ? "state" : NULL;
    if (why) {
        glimmer_note(GN_NOSEND, "glimmer: not sending (%s) step=%u wp=%u state=%u settled=%u", why, step, wp, state,
                     s_glimmer.still_frames >= 60);
        if (test_mode_log() && g_frame % 60 == 0) {
            char line[64];
            snprintf(line, sizeof line, "glimmer nosend reason=%s", why);
            test_log_line(line);
        }
        return;
    }
    if (g_frame % 30) return;
    uint8_t msg[12 + W_MOBY + W_GLIMMER_AI_BYTES];
    const int n = glimmer_build(msg, 1, mole, ai);
    if (!spyro_mp_net_send_msg(msg, n)) return;
    glimmer_note(GN_SEND, "glimmer: snapshot sent step=%u wp=%u state=%u", step, wp, state);
    if (test_mode_log()) {
        char line[96];
        snprintf(line, sizeof line, "glimmer send step=%u wp=%u state=%u", step, wp, state);
        test_log_line(line);
    }
}

static void glimmer_reject(int from, const char* reason, unsigned step, unsigned wp, uint32_t ai, unsigned lstate) {
    const uint32_t local = ai ? glimmer_progress(ai) : 0;
    glimmer_note(GN_APPLY, "glimmer: snapshot rejected (%s) from=%d step=%u wp=%u local_step=%u local_wp=%u lstate=%u held=%u",
                 reason, from, step, wp, local >> 16, local & 0xFFFFu, lstate, psx_mod_read_word(W_GLIMMER_HELD_ROCK));
    if (!test_mode_log()) return;
    char line[200];
    snprintf(line, sizeof line, "glimmer reject from=%d reason=%s step=%u wp=%u local_step=%u local_wp=%u lstate=%u",
             from, reason, step, wp, local >> 16, local & 0xFFFFu, lstate);
    test_log_line(line);
}

static void glimmer_apply(const uint8_t* msg, int len, int from, const Player* me, const Player* others, int n_others) {
    const int gameplay = me != NULL;
    uint16_t level;
    if (len < 6) return;
    memcpy(&level, msg + 4, 2);
    const unsigned rstep = msg[2];
    unsigned rwp = 0;
    if (len >= 8) { uint16_t w; memcpy(&w, msg + 6, 2); rwp = w; }
    glimmer_note(GN_RECV, "glimmer: snapshot received from=%d step=%u wp=%u kind=%u", from, rstep, rwp, msg[1]);
    if (level != g_level || level != W_GLIMMER) { glimmer_reject(from, "level", rstep, rwp, 0, 0); return; }
    if (s_glimmer.finished) return;
    const uint32_t mole = glimmer_mole();
    const uint32_t ai = mole ? psx_mod_read_word(mole) : 0;
    if (!mole || !in_ram(ai)) { glimmer_reject(from, "nomole", rstep, rwp, 0, 0); return; }
    const unsigned lstate = psx_mod_read_byte(mole + 0x48);
    if (msg[1] == 2) {
        if (psx_mod_read_byte(ai + 0x50) >= W_GLIMMER_STEPS) return;
        s_glimmer.finished = 1;
        for (uint32_t k = 0; k < W_GLIMMER_STEPS; ++k) {
            const uint32_t l = glimmer_lizard(ai, k);
            if (l) glimmer_remove_lizard((int)((l - g_base) / W_MOBY));
        }
        const uint32_t rock = glimmer_rock(ai, mole);
        if (rock && g_cpu) despawn_spawned(rock);
        psx_mod_write_byte(mole + 0x48, 1);
        wr16(ai + 0x56, 0);
        psx_mod_write_word(W_GLIMMER_HUD, 0);
        if (psx_mod_read_word(W_GLIMMER_CONTEXT) == 1) psx_mod_write_word(W_GLIMMER_CONTEXT, 0);
        glimmer_note(GN_APPLY, "glimmer: finished received from=%d", from);
        if (test_mode_log()) {
            char line[64];
            snprintf(line, sizeof line, "glimmer finished from=%d", from);
            test_log_line(line);
        }
        return;
    }
    const unsigned kind = msg[1];
    if ((kind != 1 && kind != 3) || !gameplay) return;
    uint16_t rlen;
    memcpy(&rlen, msg + 8, 2);
    const unsigned step = msg[2];
    if (len < 10 || rlen != W_GLIMMER_AI_BYTES || len != 12 + W_MOBY + W_GLIMMER_AI_BYTES ||
        step > 5 || step < 1) { glimmer_reject(from, "len", step, rwp, ai, lstate); return; }
    const uint16_t wp = (uint16_t)rwp;
    const uint8_t* mb = msg + 12;
    const uint8_t* ab = mb + W_MOBY;
    if ((uint32_t)(mb[0x36] | mb[0x37] << 8) != W_GLIMMER_MOLE) { glimmer_reject(from, "type", step, wp, ai, lstate); return; }
    const uint32_t remote = ((uint32_t)step << 16) | wp;
    const uint32_t local = glimmer_progress(ai);
    /* keep = same step: only the mole's pose moves, the local rock, lizards,
     * HUD and context stay. */
    int keep = 0;
    if (kind == 3) {
        if (remote < local) {
            if (g_frame % 60 == 0) glimmer_reject(from, "progress", step, wp, ai, lstate);
            return;
        }
        if (lstate == 7 || lstate == 10 || lstate == 11) { glimmer_reject(from, "state", step, wp, ai, lstate); return; }
        if ((lstate == 2 || lstate == 21) && we_own(me, others, n_others, rd(mole + 0x0C), rd(mole + 0x10), rd(mole + 0x14))) {
            if (g_frame % 60 == 0) glimmer_reject(from, "owner", step, wp, ai, lstate);
            return;
        }
        keep = step == (local >> 16);
    } else {
        /* Closes the walk at the lizard stop. A partner who has not seen it start
         * is also idle on the same waypoint, and must not cancel ours. */
        if (remote == local && (lstate == 2 || lstate == 21) && mb[0x48] == 0 && s_glimmer.walker == from + 1) keep = 1;
        else if (remote <= local) {
            if (g_frame % 60 == 0) glimmer_reject(from, "progress", step, wp, ai, lstate);
            return;
        }
        if (lstate == 7 || lstate == 10 || lstate == 11) { glimmer_reject(from, "state", step, wp, ai, lstate); return; }
    }
    /* A rock in Spyro's mouth must not be despawned, but the progress still
     * applies: keep the local rock (it can hit the next lizard). */
    const int keep_rock = keep || psx_mod_read_word(W_GLIMMER_HELD_ROCK) != 0;
    if (!g_cpu) return;
    const uint32_t local_rock_ptr = psx_mod_read_word(ai + 0x34);
    if (!keep_rock) {
        const uint32_t rock = glimmer_rock(ai, mole);
        if (rock) despawn_spawned(rock);
    }
    for (uint32_t off = 4; off < W_MOBY; off += 4) {
        if (off == 0x04 || off == 0x34) continue;
        uint32_t w; memcpy(&w, mb + off, 4);
        psx_mod_write_word(mole + off, w);
    }
    for (uint32_t off = 0; off < W_GLIMMER_AI_BYTES; off += 4) {
        if (off == 0x34 || (keep && off == 0x56)) continue;
        uint32_t w; memcpy(&w, ab + off, 4);
        psx_mod_write_word(ai + off, w);
    }
    psx_mod_write_word(ai + 0x34, keep_rock ? local_rock_ptr : 0);   /* the local rock stays */
    if (!keep) wr16(ai + 0x56, 0);
    const uint32_t route = psx_mod_read_word(ai + 0x30);
    if (in_ram(route)) wr16(route + 2, wp);
    if (!keep) {
        for (uint32_t k = 0; k < step; ++k) {
            const uint32_t l = glimmer_lizard(ai, k);
            if (l) glimmer_remove_lizard((int)((l - g_base) / W_MOBY));
        }
        const uint32_t cur = glimmer_lizard(ai, step);
        if (cur) psx_mod_write_byte(cur + 0x49, 1);
        psx_mod_write_word(W_GLIMMER_CONTEXT, 1);
        psx_mod_write_word(W_GLIMMER_HUD, step);
    }
    s_glimmer.still_frames = 0;
    if (kind == 3) s_glimmer.walker = from + 1;
    s_glimmer.last_step = (uint8_t)step;
    if (kind == 3) glimmer_note(GN_APPLY, "glimmer: walk applied from=%d step=%u wp=%u", from, step, wp);
    else glimmer_note(GN_APPLY, "glimmer: snapshot applied from=%d step=%u wp=%u", from, step, wp);
    if (test_mode_log() && kind == 1) {
        char line[128];
        snprintf(line, sizeof line, "glimmer apply from=%d step=%u wp=%u local_step=%u local_wp=%u",
                 from, step, wp, local >> 16, local & 0xFFFFu);
        test_log_line(line);
    }
}

static int glimmer_local(int i, uint32_t type) {
    switch (type) {
    /* The checkpoint zap continues directly into a second dialogue
     * at 0x80074718. Only this Spyro can advance that tutorial. */
    case W_GLIMMER_ZOE: return i == W_GLIMMER_TUTORIAL_ZOE;
    /* The big gem's lamp mask launches the camera sequence. Keep its
     * inputs, scripted actors and spawned effects on the same client. */
    case W_GLIMMER_CUTTER:
    case W_GLIMMER_LAMP:
    case W_GLIMMER_LAMP_LIGHT:
    case W_GLIMMER_GEM_ORBIT:
    case W_GLIMMER_GEM_PARTICLE:
    case W_GLIMMER_LAMP_TIMER:
    case W_GLIMMER_BIG_GEM:
    /* The mole's AI holds the pointer to its locally spawned rock (+0x34)
     * and the relocation timer (+0x56): both are local to each client. */
    case W_GLIMMER_LIZARD:
    case W_GLIMMER_ROCK:
    case W_GLIMMER_LIZARD_MARKER:
    case W_GLIMMER_MOLE:
        return 1;
    default: return 0;
    }
}

static void glimmer_reset(void) { memset(&s_glimmer, 0, sizeof s_glimmer); }

static void glimmer_paused(uint32_t state) {
    (void)state;
    glimmer_send_finished();
}

static int glimmer_receive(const Packet* p) {
    if (p->len < 6 || p->msg[0] != W_GLIMMER_MSG) return 0;
    const Tick* t = p->tick;
    glimmer_apply(p->msg, p->len, p->from, t ? t->me : NULL, t ? t->others : NULL, t ? t->n_others : 0);
    return 1;
}

static void glimmer_late_tick(const Tick* t) { tick_glimmer(t->me, t->others, t->n_others); }

const LevelModule glimmer_level = {
    .id = W_GLIMMER,
    .load = glimmer_reset,
    .reset = glimmer_reset,
    .paused = glimmer_paused,
    .receive = glimmer_receive,
    .late_tick = glimmer_late_tick,
    .local_actor = glimmer_local,
};
