/* Hurricos. The diodes and switches merge for the whole visit. Storm thieves are a
 * visit-wide objective: send logical identities and transforms only. Never copy a path,
 * bucket, socket pointer, native talk queue or a player's held-object pointer. */
#include "../world/level.h"

#define W_DIODE_TYPE  0x38u
#define W_DIODE_PHASE 0x44u   /* word in the AI block */
#define W_DIODE_PLACING 2u
#define W_DIODE_COUNT 0x80066F50u
#define W_HURRICOS_SWITCHES 0x800671C0u

/* Fixed NTSC-U pickup IDs. Two pairs can each serve either of two sockets. */
static const unsigned diode_ids[6] = {163, 164, 166, 167, 197, 210};
static uint8_t s_diodes, s_sockets, s_fan_buttons;
static const uint8_t h_balls[] = {178,179,182,183,184,185,186,191};
static const uint8_t h_posts[] = {180,188,189,190,192,193,194,195};
static const uint16_t h_thieves[] = {238,245,247,249,250,251,252,253,256,258};

typedef struct {
    uint32_t stamp, pos[3], sequence;
    uint8_t post, moving, mouth, pad; /* post 1..8, zero for loose or carried; mouth: Spyro has it inside */
} HBall;

typedef struct {
    uint32_t pos[3], angles, anim;
    uint8_t visible, scale, frame, pad;
} HThief;

typedef struct {
    uint8_t tag, level, leader, active;
    uint32_t base, serial, kills[10];
    HBall balls[8];
    HThief thieves[10];
} HRoom;
_Static_assert(sizeof(HRoom) <= SPYRO_MP_MSG_MAX, "Storm summary must fit a world message");

static struct {
    HRoom room;
    unsigned clock, tick, finish, winner, mask, seated, dirty, reload, ready;
    unsigned last[SPYRO_MP_MAX_PLAYERS], applied[8], missing[8], dying[10];
} storm;

static uint32_t h_moby(unsigned id) { return g_base + id * W_MOBY; }

static uint32_t h_ai(unsigned id) { return psx_mod_read_word(h_moby(id)); }

static unsigned h_state(unsigned id) { return psx_mod_read_byte(h_moby(id) + 0x48); }

static int h_awarded(void) { return psx_mod_read_byte(W_LEVEL_ORBS + 4) & 2; }

static int h_reward_player(void) {
    return storm.finish && g_frame - storm.finish >= 15 &&
           storm.winner == (unsigned)spyro_mp_net_my_slot();
}

/* Hidden thieves wait on their routes with collision geometry still
 * attached. A charge through the entrance can hit both 249 and 250.
 * Clear contact before the overlay consumes it and drops their loot. */
static void h_filter_contact(unsigned id, uint32_t m) {
    uint32_t damage = psx_mod_read_word(m + 0x18);
    if (!damage || psx_mod_read_byte(m + 0x4C) == 40 || moby_type(m) != 47) return;
    if (test_mode_log()) {
        char line[96];
        snprintf(line, sizeof line, "storm hidden=%u ignored damage=%x", id, damage);
        test_log_line(line);
    }
    psx_mod_write_word(m + 0x18, 0);
}

static void h_update_actors(CPUState* cpu) {
    if (g_base && g_level == W_HURRICOS && g_count > 258 &&
        psx_mod_read_word(W_MOBYS_PTR) == g_base && spyro_mp_net_my_slot() >= 0) {
        for (unsigned j = 0; j < 10; ++j)
            h_filter_contact(h_thieves[j], h_moby(h_thieves[j]));
    }
    g_mp_api->base(cpu);
}

/* This call precedes the NPC's test of +49 and the forced teleport in
 * the same update. Do not let a local early completion start the scene. */
static void h_reward_check(CPUState* cpu) {
    uint32_t npc = h_moby(42);
    /* Actor 257 sets +49 only after the lightning and camera path finish.
     * The spectator runs the effects without taking the camera or zap. */
    if (storm.ready && (!h_reward_player() || h_state(257) != 3))
        psx_mod_write_byte(npc + 0x49, 0);
    if (h_awarded()) {
        psx_mod_write_byte(0x80067148u, psx_mod_read_byte(0x80067148u) | 2);
        psx_mod_write_byte(0x80066FF0u, psx_mod_read_byte(0x80066FF0u) | 2);
        if (storm.finish) cpu->v0 = 0;
        return;
    }
    if (!storm.ready && !storm.finish) return;
    cpu->v0 = 10 - popcount16(storm.mask);
}

/* Lamport stamps order observed contributions. Concurrent actions use
 * the lower slot as a stable tie breaker. Duplicate kills keep the first. */
static unsigned h_stamp(unsigned slot) {
    storm.dirty = 1;
    return (++storm.clock << 4) | (15 - slot);
}

static int h_complete(const HRoom* room) {
    unsigned posts = 0;
    for (int j = 0; j < 10; ++j) if (!room->kills[j]) return 0;
    for (int j = 0; j < 8; ++j) {
        const HBall* ball = &room->balls[j];
        if (!ball->stamp || ball->moving || !ball->post || ball->post > 8) return 0;
        posts |= 1u << (ball->post - 1);
    }
    return posts == 255;
}

static void h_send(void) {
    HRoom* r = &storm.room;
    r->tag = 'V';
    r->level = W_HURRICOS;
    r->base = g_base;
    ++r->serial;
    spyro_mp_net_send_msg((uint8_t*)r, sizeof *r);
}

static void h_receive(const uint8_t* msg, int from) {
    HRoom in;
    memcpy(&in, msg, sizeof in);
    if ((unsigned)from >= SPYRO_MP_MAX_PLAYERS || in.base != g_base ||
        in.serial <= storm.last[from] || !in.active || (h_awarded() && storm.finish)) return;
    if (h_awarded() && !h_complete(&in)) return;
    storm.last[from] = in.serial;
    HRoom* r = &storm.room;
    r->active = 1;
    for (unsigned j = 0; j < 10; ++j) {
        unsigned stamp = in.kills[j];
        if (!stamp || stamp >= 0x80000000u) continue;
        if ((stamp >> 4) > storm.clock) storm.clock = stamp >> 4;
        if (!r->kills[j] || stamp < r->kills[j]) r->kills[j] = stamp;
    }
    for (unsigned j = 0; j < 8; ++j) {
        HBall *a = &r->balls[j], *b = &in.balls[j];
        if (!b->stamp || b->stamp >= 0x80000000u || b->post > 8 || b->moving > 1) continue;
        if ((b->stamp >> 4) > storm.clock) storm.clock = b->stamp >> 4;
        if (b->stamp > a->stamp || (b->stamp == a->stamp && b->sequence > a->sequence))
            *a = *b;
    }
    if (in.leader == from && r->leader == from)
        memcpy(r->thieves, in.thieves, sizeof r->thieves);
}

static unsigned h_post(uint32_t ball, uint32_t p) {
    uint32_t link = psx_mod_read_word(p + 0x20);
    for (unsigned j = 0; j < 8; ++j)
        if (link == h_moby(h_posts[j]) && psx_mod_read_word(h_ai(h_posts[j]) + 0x10) == ball)
            return j + 1;
    return 0;
}

static void h_sample(const Player* me, const Player* peers, int n) {
    /* The native exit volume can be skipped by the reward teleport. */
    if (h_awarded() && psx_mod_read_word(0x80066F30u) == 1)
        psx_mod_write_word(0x80066F30u, 0);
    storm.ready = 0;
    if (g_count <= 258 || moby_type(h_moby(42)) != 49 || moby_type(h_moby(223)) != 92 ||
        !in_ram(h_ai(42)) || !in_ram(h_ai(223))) return;
    for (int j = 0; j < 8; ++j)
        if (moby_type(h_moby(h_posts[j])) != 53 || moby_type(h_moby(h_balls[j])) != 52 ||
            !in_ram(h_ai(h_posts[j]) + 0x30) || !in_ram(h_ai(h_balls[j]) + 0x30)) return;
    HRoom* r = &storm.room;
    const unsigned tick = psx_mod_read_word(W_LEVEL_TICK);
    unsigned slot = me->slot, leader = slot, present = 1u << slot;
    for (int j = 0; j < n; ++j) {
        unsigned other = peers[j].slot;
        present |= 1u << other;
        if (other < leader) leader = other;
    }
    if (tick < storm.tick) storm.reload = 1;
    storm.tick = tick;
    storm.ready = 1;
    /* A checkpoint can respawn the entire cast even with the orb saved.
     * Rebuild the final layout without sampling the fresh intro as play. */
    if (h_awarded()) {
        storm.reload = 0;
        return;
    }
    if (storm.reload) {
        memset(storm.applied, 0, sizeof storm.applied);
        storm.finish = 0;
    }
    const int takeover = leader == slot && r->leader != slot;
    r->leader = leader;
    if (psx_mod_read_word(0x80066F30u)) r->active = 1;
    for (unsigned j = 0; j < 10; ++j) {
        unsigned id = h_thieves[j], state = h_state(id);
        uint32_t m = h_moby(id);
        /* Discard hidden contact before a received pose can reveal this thief. */
        h_filter_contact(id, m);
        if (!r->kills[j] && (state == 2 || state == 3 || state == W_DESPAWNED)) {
            r->kills[j] = h_stamp(slot);
            r->active = 1;
        }
        if (r->kills[j] || !in_ram(h_ai(id))) continue;
        if (takeover && state == 1) psx_mod_write_byte(m + 0x48, 0);
        if (leader != slot) continue;
        HThief* t = &r->thieves[j];
        for (int k = 0; k < 3; ++k) t->pos[k] = psx_mod_read_word(m + 12 + k*4);
        t->angles = psx_mod_read_word(m + 0x44);
        t->anim = psx_mod_read_word(m + 0x3C);
        t->frame = psx_mod_read_byte(m + 0x40);
        /* An uninitialized route has range 32. Only dispatch sets 40. */
        t->visible = psx_mod_read_byte(m + 0x4C) == 40 ? 40 : 0;
        t->scale = psx_mod_read_byte(m + 0x4F);
    }
    for (unsigned j = 0; j < 8; ++j) {
        unsigned id = h_balls[j], state = h_state(id);
        uint32_t m = h_moby(id), p = h_ai(id);
        /* The two introductory actors pass 178 between themselves. */
        if (!j && (h_state(254) < 0x80 || h_state(255) < 0x80)) continue;
        HBall* b = &r->balls[j];
        unsigned post = h_post(m, p), owner = 15 - (b->stamp & 15);
        int moving = state >= 1 && state <= 5;
        int stolen = state == 10 && leader == slot;
        if (stolen) {
            stolen = 0;
            for (int k = 0; k < 10; ++k)
                if (!r->kills[k] && in_ram(h_ai(h_thieves[k])) &&
                    psx_mod_read_word(h_ai(h_thieves[k]) + 0x2C) == m) stolen = 1;
        }
        if (storm.reload && b->stamp && !b->moving) continue;
        if (b->moving && owner != slot && !(present & (1u << owner))) ++storm.missing[j];
        else storm.missing[j] = 0;
        /* State 10 on a replica is render-only. A missing carrier releases
         * its ball at its last replicated position after a short grace. */
        if (b->moving && ((leader == slot && storm.missing[j] > 120) || (owner == slot && (storm.reload ||
            (state == 10 && !stolen))))) {
            psx_mod_write_byte(m + 0x48, 3);
            psx_mod_write_byte(m + 0x4C, 40);
            psx_mod_write_byte(m + 0x4D, 1);
            state = 3;
            for (int k = 0; k < 3; ++k) {
                psx_mod_write_word(m + 12 + k*4, b->pos[k]);
                psx_mod_write_word(p + 12 + k*4, 0);
            }
            b->stamp = h_stamp(slot);
            storm.applied[j] = b->stamp;
            moving = 1;
        } else if (b->moving && owner != slot && !stolen && !post) continue;
        if (storm.applied[j] != b->stamp && b->stamp && !moving && !stolen) continue;
        if (!post && b->post && !stolen && !moving) continue;
        /* The intro can end outside the challenge volume. By the time the
         * survivor escapes, 178 may already be resting on the ground.
         * Publish that first free pose even though its state is still 0. */
        int released = !j && !b->stamp && h_state(254) == W_DESPAWNED &&
                       h_state(255) == W_DESPAWNED && !state;
        if (released || post != b->post || (moving || stolen) != b->moving) {
            b->stamp = h_stamp(slot);
            b->post = post;
            b->moving = moving || stolen;
            r->active = 1;
            if (released && test_mode_log()) test_log_line("storm intro released ball 178");
        }
        if (!b->stamp || post) continue;
        if (15 - (b->stamp & 15) == slot) {
            for (int k = 0; k < 3; ++k) b->pos[k] = psx_mod_read_word(m + 12 + k*4);
            if (moving || stolen) ++b->sequence;
            b->mouth = state == 1 || state == 2;   /* 2: leaving it, still at the old place */
        }
    }
    storm.reload = 0;
}

/* Replica state 1 skips native movement, including the spatial update.
 * The flame search walks local bucket lists, not the rendered poses. */
static void h_relink_thief(uint32_t m, const HThief* t) {
    const unsigned cell = (t->pos[0] >> 13) + 32u * (t->pos[1] >> 13);
    const int16_t old = (int16_t)psx_mod_read_word(m + 0x34);
    if (old < 0 || (unsigned)old == cell || !g_cpu) return;
    CPUState saved = *g_cpu;
    g_cpu->a0 = m;
    g_cpu->a1 = 2;
    g_mp_api->call(g_cpu, 0x80041538u);
    *g_cpu = saved;
    if (test_mode_log()) {
        char line[96];
        snprintf(line, sizeof line, "storm thief=%u bucket=%d target=%u actual=%d",
                 (m - g_base) / W_MOBY, old, cell, (int16_t)psx_mod_read_word(m + 0x34));
        test_log_line(line);
    }
}

static void h_project(unsigned slot, int peers) {
    HRoom* r = &storm.room;
    if (!storm.ready) return;
    if (!r->active) return;
    if (h_awarded() && !storm.finish && !h_complete(r)) return;
    /* A guest joining mid-round and a player respawning both start with
     * the demonstration pair. End it locally before assigning ball 178. */
    for (unsigned id = 254; id <= 255; ++id) {
        if (h_state(id) >= 0x80) continue;
        despawn_spawned(h_moby(id));
        if (!r->balls[0].stamp && h_state(178) != 1) {
            uint32_t ball = h_moby(178), ai = h_ai(178);
            for (int d = 0; d < 3; ++d) {
                psx_mod_write_word(ball + 12 + 4*d, psx_mod_read_word(ai + 4*d));
                psx_mod_write_word(ai + 12 + 4*d, 0);
            }
            psx_mod_write_byte(ball + 0x48, 0);
            psx_mod_write_byte(ball + 0x4C, 40);
            psx_mod_write_byte(ball + 0x4D, 1);
        }
    }
    psx_mod_write_byte(h_moby(42) + 0x4A, 0xFF);
    unsigned reserved = 0, occupied = 0, mask = 0, latest = 0;
    int leader = slot == r->leader;
    /* Resolve simultaneous throws into the same empty socket. The losing
     * ball stays loose. Never leave a second back-reference on the post. */
    for (unsigned j = 0; j < 8; ++j) {
        HBall* b = &r->balls[j];
        if (!b->post) continue;
        for (unsigned k = 0; k < 8; ++k)
            if (r->balls[k].post == b->post && r->balls[k].stamp > b->stamp) {
                uint32_t p = h_ai(h_balls[j]);
                for (int d = 0; d < 3; ++d) b->pos[d] = psx_mod_read_word(p + 4*d);
                b->post = 0;
                b->stamp = h_stamp(slot);
                break;
            }
    }
    for (unsigned k = 0; k < 8; ++k) {
        uint32_t post = h_ai(h_posts[k]), ball = 0;
        for (unsigned j = 0; j < 8; ++j)
            if (r->balls[j].post == k + 1) ball = h_moby(h_balls[j]);
        psx_mod_write_word(post + 0x10, ball);
        if (ball) occupied |= 1u << k;
    }
    for (unsigned j = 0; j < 8; ++j) {
        HBall* b = &r->balls[j];
        if (!b->stamp) continue;
        uint32_t m = h_moby(h_balls[j]), p = h_ai(h_balls[j]);
        unsigned changed = storm.applied[j] != b->stamp;
        storm.applied[j] = b->stamp;
        if (b->post) {
            uint32_t post = h_moby(h_posts[b->post - 1]);
            if (b->stamp > latest) latest = b->stamp;
            if (psx_mod_read_word(p + 0x20) == post && !h_state(h_balls[j])) continue;
            uint32_t z = psx_mod_read_word(post + 20) + 130;
            psx_mod_write_word(p + 0x20, post);
            psx_mod_write_word(p + 0x24, z);
            psx_mod_write_word(p + 0x28, 0);
            psx_mod_write_word(p + 0x2C, 1);
            psx_mod_write_word(m + 12, psx_mod_read_word(post + 12));
            psx_mod_write_word(m + 16, psx_mod_read_word(post + 16));
            psx_mod_write_word(m + 20, z);
        } else {
            psx_mod_write_word(p + 0x20, 0);
            if (b->moving && 15 - (b->stamp & 15) == slot) {
                psx_mod_write_byte(m + 0x4A, 0xFF);
                continue;
            }
            if (!changed && !b->moving) continue;
            for (int k = 0; k < 3; ++k) psx_mod_write_word(m + 12 + k*4, b->pos[k]);
        }
        psx_mod_write_byte(m + 0x48, b->moving ? 10 : 0);
        psx_mod_write_byte(m + 0x4A, 0x20);
        /* Nobody sees or bumps into a ball inside a mouth: its body waits far below. */
        const int inside = b->moving && b->mouth;
        psx_mod_write_byte(m + 0x4C, inside ? 0 : 40);
        psx_mod_write_byte(m + 0x4D, !inside);
        if (inside) psx_mod_write_word(m + 20, b->pos[2] - 0x2000u);
    }
    for (unsigned j = 0; j < 10; ++j) {
        unsigned id = h_thieves[j], state = h_state(id);
        uint32_t m = h_moby(id), p = h_ai(id);
        if (r->kills[j]) {
            mask |= 1u << j;
            if (r->kills[j] > latest) latest = r->kills[j];
            /* Hidden actors cannot finish the death animation. Native
             * cleanup at 79FA4 may revisit them, so unlink only once and
             * leave the bucket index at -1, just like native Despawn. */
            if (state < 0x80 && ((state != 2 && state != 3) || ++storm.dying[j] > 90))
                despawn_spawned(m);
            continue;
        }
        if (!in_ram(p) || state >= 0x80) continue;
        psx_mod_write_byte(m + 0x4A, 0xFF);
        if (!leader) {
            /* State 1 skips path selection but still accepts local hits. */
            HThief* t = &r->thieves[j];
            psx_mod_write_byte(m + 0x48, 1);
            psx_mod_write_word(p + 0x30, 0);
            psx_mod_write_word(p + 0x2C, 0);
            if (!t->pos[0] || t->pos[0] >= 0x40000 || t->pos[1] >= 0x40000) continue;
            for (int k = 0; k < 3; ++k) psx_mod_write_word(m + 12 + k*4, t->pos[k]);
            h_relink_thief(m, t);
            psx_mod_write_word(m + 0x44, t->angles);
            psx_mod_write_word(m + 0x3C, t->anim);
            psx_mod_write_byte(m + 0x40, t->frame);
            psx_mod_write_byte(m + 0x4C, t->visible);
            psx_mod_write_byte(m + 0x4D, !!t->visible);
            psx_mod_write_byte(m + 0x41, !!t->visible);
            psx_mod_write_byte(m + 0x4F, t->scale);
            continue;
        }
        uint32_t target = psx_mod_read_word(p + 0x30);
        if (!target) continue;
        unsigned k = 0;
        while (k < 8 && target != h_moby(h_posts[k])) ++k;
        if (k == 8 || !(occupied & (1u << k)) || (reserved & (1u << k))) {
            psx_mod_write_word(p + 0x30, 0);
            psx_mod_write_byte(m + 0x48, 0);
        } else reserved |= 1u << k;
    }
    for (unsigned j = 0; j < 8; ++j)
        psx_mod_write_word(h_ai(h_posts[j]) + 0x14, (reserved >> j) & 1);
    storm.mask = mask;
    storm.seated = occupied;
    psx_mod_write_word(0x80066FECu, 10 - popcount16(mask));
    uint32_t controller = h_ai(223);
    /* Once all stations are filled the native scheduler may dispatch the
     * remaining thieves immediately, including after a checkpoint reset. */
    if (occupied == 255 && mask != 1023 && leader) psx_mod_write_word(controller + 4, 1);
    if (occupied == 255 && mask == 1023) {
        /* Keep the native sequence ticking even for a distant finisher. */
        psx_mod_write_byte(h_moby(257) + 0x4A, 0xFF);
        unsigned winner = 15 - (latest & 15);
        if (!storm.finish || winner != storm.winner) storm.finish = g_frame;
        storm.winner = winner;
    } else storm.finish = 0;
    if (test_mode_log() && (storm.dirty || !(g_frame % 60) || storm.finish == g_frame)) {
        char line[192];
        snprintf(line, sizeof line, "storm slot=%u leader=%u tick=%u kills=%03x posts=%02x reserved=%02x npc=%u/%u winner=%d flags=%x",
            slot, r->leader, storm.tick, mask, occupied, reserved, h_state(42),
            psx_mod_read_byte(h_moby(42)+0x49), storm.finish ? (int)storm.winner : -1,
            psx_mod_read_byte(0x80067148u));
        test_log_line(line);
    }
    unsigned interval = h_awarded() ? W_SUMMARY : leader ? 4 : 8;
    if (peers && (storm.dirty || !(g_frame % interval))) h_send();
    storm.dirty = 0;
}

/* Merge identities, never a peer's pose or timer. A local phase 2 reserves
 * its socket until native code debits the HUD and advances to phase 3.
 * Matching by socket lets peers pick interchangeable diodes in either order. */
static void hurricos_tick(void) {
    /* 800732E4 handles an already pressed switch without starting the
     * local hit timer at 800732D4. Preserve unrelated level flags. */
    const uint32_t switches = psx_mod_read_word(W_HURRICOS_SWITCHES);
    const unsigned prior_buttons = s_fan_buttons;
    for (unsigned j = 0; j < 3; ++j) {
        unsigned id = 170 + j, bit = 1u << j;
        if (id >= (unsigned)g_count || moby_type(h_moby(id)) != 123 ||
            !in_ram(h_ai(id)) || !in_ram(h_ai(id) + 0x13) || psx_mod_read_word(h_ai(id)) != j)
            continue;
        unsigned fan = psx_mod_read_word(h_ai(id) + 0x0C);
        if (fan >= (unsigned)g_count || moby_type(h_moby(fan)) != 77) continue;
        uint32_t button = h_moby(id);
        unsigned phase = h_state(id), camera = psx_mod_read_byte(button + 0x49);
        /* The native hit sets the bit before the camera reaches the fan.
         * Publish when slowing starts, or immediately for a saved switch. */
        if ((switches & bit) && !(phase == 1 && camera && !h_state(fan)))
            s_fan_buttons |= bit;
        if (!(s_fan_buttons & bit) || camera) continue;
        /* The short button update radius can leave a distant fan at full
         * speed even after a checkpoint. Run the saved-switch path once. */
        if (phase < 2) psx_mod_write_byte(button + 0x4A, 0xFF);
        else if (phase == 2 && psx_mod_read_byte(button + 0x4A) == 0xFF)
            psx_mod_write_byte(button + 0x4A, 8);
    }
    if (s_fan_buttons != (switches & 7))
        psx_mod_write_word(W_HURRICOS_SWITCHES, switches | s_fan_buttons);
    if (prior_buttons != s_fan_buttons) send_level_events();
    uint32_t ai[6], phase[6];
    unsigned reserved = 0, carried = 0;
    const unsigned before = s_diodes | (s_sockets << 8);
    for (unsigned i = 0; i < 6; ++i) {
        const uint32_t m = g_base + diode_ids[i] * W_MOBY;
        if (diode_ids[i] >= (unsigned)g_count || moby_type(m) != W_DIODE_TYPE) return;
        ai[i] = psx_mod_read_word(m);
        if (!in_ram(ai[i]) || !in_ram(ai[i] + 0x5B)) return;
        phase[i] = psx_mod_read_word(ai[i] + W_DIODE_PHASE);
        if (phase[i] > 4) return;
    }
    /* Receiving a robot's consumed link or death skips 80076B40/8007674C.
     * Release only the spawn delay. The fence owns its four local beams,
     * and diode placement still owns the shutdown and collision tracks. */
    static const unsigned robots[] = {134, 153}, fences[] = {225, 276};
    for (unsigned i = 0; i < 2; ++i) {
        if (fences[i] >= (unsigned)g_count) continue;
        uint32_t robot = h_moby(robots[i]), fence = h_moby(fences[i]);
        if (moby_type(robot) != 44 || moby_type(fence) != 91 || h_state(fences[i])) continue;
        uint32_t ai_robot = h_ai(robots[i]), ai_fence = h_ai(fences[i]);
        if (!in_ram(ai_robot) || !in_ram(ai_robot + 0x2B) ||
            !in_ram(ai_fence) || !in_ram(ai_fence + 0x1B) ||
            psx_mod_read_word(ai_fence + 0x18) != 1) continue;
        unsigned state = h_state(robots[i]);
        if (state != W_DESPAWNED && state != 5 && psx_mod_read_word(ai_robot + 0x28) != UINT32_MAX)
            continue;
        psx_mod_write_word(ai_fence + 0x18, 0);
        if (test_mode_log()) {
            char line[96];
            snprintf(line, sizeof line, "Hurricos fence=%u released by robot=%u state=%u",
                     fences[i], robots[i], state);
            test_log_line(line);
        }
    }
    for (unsigned i = 0; i < 6; ++i) {
        if (phase[i]) s_diodes |= 1u << i;
        if (phase[i] < W_DIODE_PLACING) continue;
        const unsigned slot = psx_mod_read_word(ai[i] + 8);
        if (slot > 1) continue;
        const unsigned gate = psx_mod_read_word(ai[i] + 12 + 4 * slot);
        if (gate >= 6) continue;
        reserved |= 1u << gate;
        if (phase[i] > W_DIODE_PLACING) s_sockets |= 1u << gate;
        else ++carried;
        /* Checkpoint setup can reset collision after the diode has settled. */
        if (phase[i] == 4 && g_frame % 30 == 0 && psx_mod_read_word(W_LEVEL_TICK) >= W_ANIM_QUIET)
            resume_door_tracks(gate, 1);
    }
    for (unsigned i = 0; i < 6; ++i) {
        if (!(s_diodes & (1u << i)) || phase[i] >= W_DIODE_PLACING) continue;
        const uint32_t m = g_base + diode_ids[i] * W_MOBY, p = ai[i];
        if (!phase[i]) {
            /* Silent equivalent of 8007BE3C. Leave the local save queues alone. */
            psx_mod_write_byte(m + 0x48, 1);
            psx_mod_write_byte(m + 0x49, 1);
            psx_mod_write_byte(m + 0x4A, 0xFF);
            psx_mod_write_byte(m + 0x4C, 0);
            psx_mod_write_byte(m + 0x4D, 0);
            psx_mod_write_byte(m + 0x4F, 0x30);
            psx_mod_write_word(m + 0x1C, 0);
            psx_mod_write_word(p + W_DIODE_PHASE, 1);
        }
        ++carried;
        for (unsigned slot = 0; slot < 2; ++slot) {
            const unsigned gate = psx_mod_read_word(p + 12 + 4 * slot);
            const unsigned socket = psx_mod_read_word(p + 0x48 + 4 * slot);
            if (socket >= (unsigned)g_count || gate >= 6 ||
                !(s_sockets & ~reserved & (1u << gate))) continue;
            reserved |= 1u << gate;
            --carried;
            psx_mod_write_byte(g_base + socket * W_MOBY + 0x49, 1);
            psx_mod_write_byte(m + 0x44, 0);
            psx_mod_write_byte(m + 0x4C, 0x18);
            psx_mod_write_byte(m + 0x4D, 1);
            psx_mod_write_word(p + 8, slot);
            psx_mod_write_word(p + W_DIODE_PHASE, 3);
            break;
        }
    }
    const unsigned prior = psx_mod_read_word(W_DIODE_COUNT);
    if (prior != carried) psx_mod_write_word(W_DIODE_COUNT, carried);
    if (before != (unsigned)(s_diodes | (s_sockets << 8))) send_level_events();
    if (test_mode_log() && (prior != carried || g_frame % 60 == 0)) {
        char line[160];
        snprintf(line, sizeof line, "hurricos picked=%02x sockets=%02x reserved=%02x hud=%u/%u phases=%u%u%u%u%u%u",
                 s_diodes, s_sockets, reserved, prior, carried,
                 phase[0], phase[1], phase[2], phase[3], phase[4], phase[5]);
        test_log_line(line);
    }
}

static int hurricos_init(openpete_mod_t* self) { return g_mp_api->override_ovl(self, 9u, 0x8006F7A8u, h_update_actors); }

static void hurricos_scan_actor(int i, uint32_t m, uint32_t ai, uint32_t type, uint32_t len) {
    (void)m;
    (void)len;
    if (type == 53 && in_ram(ai) && in_ram(ai + 0x33)) mark_local_links(i, ai, 0x1C, 0x2C);
    if (type == W_DIODE_TYPE && in_ram(ai) && in_ram(ai + 0x5B)) {
        mark_local_links(i, ai, 0x48, 0x4C);
        mark_local_links(i, ai, 0x54, 0x58);
    }
}

static void hurricos_forget(void) { s_diodes = s_sockets = s_fan_buttons = 0; }

static void hurricos_reload(void) { storm.reload = 1; }

static void hurricos_reset(void) {
    hurricos_forget();
    memset(&storm, 0, sizeof storm);
}

static void hurricos_leave(unsigned why) {
    (void)why;
    memset(&storm, 0, sizeof storm);
}

/* These do not survive a level change either, when there is no level for a moment. */
static void hurricos_frame(const Frame* f) {
    if (f->slot < 0 || f->level != W_HURRICOS) hurricos_forget();
}

static void hurricos_paused(uint32_t state) {
    if (storm.finish && state == 1 && g_frame % 15 == 0) h_send();
}

static int hurricos_local(int i, uint32_t type) {
    /* A button's +49 drives the camera and Spyro lock. The fan and its
     * blades also use local sound handles, platform contacts and links. */
    if (type == 123 || type == 77 || type == 70) return 1;
    /* Fence beams are allocated locally, sometimes during the setup scan. */
    if (type == 91 || type == 67) return 1;
    return i == 42 || i == 223 || i == 257 || type == 47 || type == 52 || type == 53;
}

/* Each native diode runs phase 3 once, including collision playback. */
static int hurricos_local_anim(uint32_t id) { return id < 6 || (id >= 11 && id <= 13) || (id >= 17 && id <= 22); }

static void hurricos_sample(const Tick* t) { h_sample(t->me, t->others, t->n_others); }

static void hurricos_on_tick(const Tick* t) {
    hurricos_tick();
    h_project((unsigned)t->me->slot, t->n_peers);
}

static void hurricos_send_events(void) {
    if (!s_diodes && !s_fan_buttons) return;
    uint8_t msg[10] = { 'U', s_diodes };
    memcpy(msg + 2, &g_level, 2);
    memcpy(msg + 4, &g_base, 4);
    msg[8] = s_sockets;
    msg[9] = s_fan_buttons;
    spyro_mp_net_send_msg(msg, sizeof msg);
}

static int hurricos_receive(const Packet* p) {
    const uint8_t* msg = p->msg;
    if (room_packet(p, W_HURRICOS, sizeof(HRoom))) {
        if (g_base) h_receive(msg, p->from);
        return 1;
    }
    if (msg[0] != 'U' || (p->len != 9 && p->len != 10)) return 0;
    if (!same_level(msg)) return 1;
    s_diodes |= msg[1] & 63;
    s_sockets |= msg[8] & 63;
    if (p->len == 10) s_fan_buttons |= msg[9] & 7;
    return 1;
}

static int hurricos_here(void) { return g_base && psx_mod_read_word(W_LEVEL_ADDR) == W_HURRICOS; }

static int hurricos_group_count(CPUState* cpu) {
    if ((cpu->ra != 0x80079EACu && cpu->ra != 0x8007373Cu) || cpu->a0 != 1 || !hurricos_here()) return 0;
    g_mp_api->base(cpu);
    if (cpu->ra == 0x8007373Cu) {
        /* The tower has a separate group query. Let its native timer
         * run only after both objectives and the last contributor settle. */
        if (!h_awarded() && (!storm.finish || g_frame - storm.finish < 15 ||
            psx_mod_read_word(W_LEVEL_TICK) < 60)) cpu->v0 = 1;
    } else h_reward_check(cpu);
    return 1;
}

static int hurricos_sequence_camera(CPUState* cpu) {
    return cpu->ra == 0x80073784u && hurricos_here() && !h_reward_player();
}

static int hurricos_relocation(CPUState* cpu) {
    return cpu->ra == 0x8007A2F8u && g_level == W_HURRICOS && hurricos_here() && !h_reward_player();
}

static int hurricos_talk_check(CPUState* cpu) {
    const uint32_t npc = cpu->a0;
    if (!g_base || npc != g_base + 42 * W_MOBY || !psx_mod_read_byte(npc + 0x49) || h_reward_player() ||
        (psx_mod_read_byte(W_LEVEL_ORBS + 4) & 2)) return 0;
    cpu->v0 = 0;
    return 1;
}

const LevelModule hurricos_level = {
    .id = W_HURRICOS,
    .init = hurricos_init,
    .scan_actor = hurricos_scan_actor,
    .reload = hurricos_reload,
    .leave = hurricos_leave,
    .reset = hurricos_reset,
    .frame = hurricos_frame,
    .paused = hurricos_paused,
    .sample = hurricos_sample,
    .receive = hurricos_receive,
    .tick = hurricos_on_tick,
    .send_events = hurricos_send_events,
    .awarded = h_awarded,
    .local_actor = hurricos_local,
    .local_anim = hurricos_local_anim,
    .on_group_count = hurricos_group_count,
    .on_sequence_camera = hurricos_sequence_camera,
    .on_relocation = hurricos_relocation,
    .on_talk_check = hurricos_talk_check,
};
