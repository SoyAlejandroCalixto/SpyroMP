/* Each bit names a fixed objective, never a spawned effect. Keep the two
 * courses separate even though both use ring class 0x142. */
typedef struct {
    uint8_t tag, level, orb, version;
    uint32_t attempt, hits, seen[SPYRO_MP_MAX_PLAYERS];
    uint32_t elapsed, out;
} SpeedwayMessage;

static SpeedwayMessage course;
static uint32_t course_tick, course_sent, course_done;
/* A dropped departure or a disconnect must not strand the results menu. */
static unsigned course_live[SPYRO_MP_MAX_PLAYERS];
static uint32_t course_out[SPYRO_MP_MAX_PLAYERS];
static int course_waiting;
static atomic_uint course_retry_hint;

int spyro_mp_retry_hint(unsigned* grey) {
    const unsigned hint = atomic_load(&course_retry_hint);
    *grey = hint & 255u;
    return (int)(hint >> 8);
}

static void speedway_wait(int waiting) {
    if (course_waiting && !waiting) atomic_store(&course_retry_hint, 0);
    course_waiting = waiting;
}

/* The native results renderer takes a palette index as its fourth argument.
 * Match the localized Retry string and leave Exit and the cursor alone. */
static void speedway_result_label(CPUState* cpu) {
    const uint32_t palette = 0x800637D4u + 13 * 4;
    uint32_t saved = 0;
    if (course_waiting && cpu->a1 == 176 && psx_mod_read_word(W_STATE_ADDR) == 2 &&
        cpu->a0 == psx_mod_read_word(0x80061B10u + 4 * psx_mod_read_word(0x80067118u))) {
        /* Follow the native blink. Brighten grey only for this draw. */
        const unsigned grey = cpu->a3 ? 184u : 128u;
        if (cpu->a3) {
            saved = psx_mod_read_word(palette);
            psx_mod_write_word(palette, (saved & 0xFF000000u) | grey * 0x010101u);
        }
        cpu->a3 = 13;
        atomic_store(&course_retry_hint, (cpu->a2 << 8) | grey);
    }
    g_mp_api->base(cpu);
    if (saved) psx_mod_write_word(palette, saved);
}

#define W_RACE_CLOCK   0x800698ACu
#define W_RACE_ELAPSED 0x800698B0u

/* A win precedes the native award. Leave the winners' own flags alone
 * until confirmation so the results screen can still pay them. */
static int speedway_won(void) {
    return course.attempt && !course.orb && course.hits == UINT32_MAX;
}

static unsigned speedway_victories(void) {
    unsigned mask = speedway_won() ? 1u << ((course.level - W_OCEAN) / 10) : 0;
    for (unsigned i = 0; i < 4; ++i)
        if (psx_mod_read_word(0x80061960u + i * 0x58) == 1) mask |= 1u << i;
    return mask;
}

static void speedway_merge_victories(unsigned mask) {
    static const unsigned levels[] = {7, 14, 19, 24};
    if (!mask) return;
    mask &= ~speedway_victories();
    for (unsigned i = 0; i < 4; ++i) {
        if (!(mask & (1u << i))) continue;
        /* Four categories and the all-in-one bonus. Credit only gems
         * still missing after earlier awards or progress summaries. */
        for (unsigned k = 0; k < 5; ++k)
            psx_mod_write_word(0x80061950u + i * 0x58 + 4 * k, 1);
        const uint32_t gems = W_LEVEL_GEMS + 4 * levels[i];
        const unsigned prior = psx_mod_read_word(gems);
        if (prior < 400) {
            psx_mod_write_word(gems, 400);
            psx_mod_write_word(W_TOTAL_GEMS, psx_mod_read_word(W_TOTAL_GEMS) + (400 - prior));
        }
    }
}

/* The native menu moves the cursor before checking confirmation.
 * Keep Exit available while teammates finish the current attempt. */
void spyro_mp_speedway_pad(void) {
    if (!course_waiting || psx_mod_read_word(W_STATE_ADDR) != 2 ||
        psx_mod_read_word(0x800698F0u) < 7) return;
    const unsigned pressed = psx_mod_read_word(0x800683A4u);
    const unsigned row = psx_mod_read_word(0x800698F4u) ^ !!(pressed & 0xA000u);
    if (!row && (pressed & 0x840u)) psx_mod_write_word(0x800683A4u, pressed & ~0x840u);
}

/* Each group occupies eight bits in fixed-array order. Preserve Ocean's
 * original wire order. Other courses follow their native score table. */
typedef struct {
    uint32_t scorer;
    uint16_t fixed, timer, types[4];
} SpeedwayLayout;

static const SpeedwayLayout speedways[] = {
    {0x800726ECu, 68, 16, {0x142, 0x143, 0x164, 0x144}},
    {0x8007278Cu, 50,  7, {0x206, 0x064, 0x03A, 0x208}},
    {0x80072A74u, 86,  7, {0x265, 0x28D, 0x25E, 0x25F}},
    {0x80073034u, 61,  0, {0x263, 0x2C8, 0x261, 0x264}},
};

/* Metro's fixed controllers spawn the actual scoring actors. Their
 * addresses and allocation order belong to the local game. */
static uint32_t metro_child(uint32_t parent, unsigned type) {
    const uint32_t ai = psx_mod_read_word(parent);
    if (!in_ram(ai)) return 0;
    const uint32_t m = psx_mod_read_word(ai);
    if (!in_ram(m) || m < s_base + s_count * W_MOBY || (m - s_base) % W_MOBY ||
        moby_type(m) != (type == 0x206 ? 0x207 : 0x63) || gone_byte(m)) return 0;
    return m;
}

static int speedway_scored(uint32_t m, unsigned type) {
    if (despawned(m)) return 1;
    const unsigned state = psx_mod_read_byte(m + 0x48);
    switch (type) {
    case 0x206: case 0x64: {
        if (type == 0x206 && state) return 1;
        const uint32_t child = metro_child(m, type);
        return child && psx_mod_read_byte(child + 0x48) >= (type == 0x206 ? 1 : 4);
    }
    case 0x3A: return state == 2;
    case 0x25E: case 0x25F: case 0x263: case 0x264: return state != 0;
    case 0x261: return state == 5;
    default: return 0;
    }
}

static unsigned speedway_category(unsigned k) {
    static const unsigned ocean_category[] = {0, 1, 3, 2};
    return s_level == W_OCEAN ? ocean_category[k] : k;
}

static int speedway_sample(unsigned orb, uint32_t targets[32], uint32_t *result) {
    const unsigned index = (s_level - W_OCEAN) / 10;
    const SpeedwayLayout *layout = &speedways[index];
    if (s_count != layout->fixed || moby_type(s_base + layout->timer * W_MOBY) != 0x402 ||
        psx_mod_read_word(0x80066F1Cu) != layout->scorer ||
        psx_mod_read_word(0x80069894u) != index) return 0;
    uint32_t done = 0;
    if (orb) {
        /* Only Ocean's orb uses the ring protocol. Other challenges
         * retain their own actors, timers and camera. */
        if (s_level != W_OCEAN || psx_mod_read_byte(0x8006ABF9u)) return 0;
        for (unsigned j = 0; j < 20; ++j) {
            const uint32_t m = targets[j] = s_base + (47 + j) * W_MOBY;
            if (moby_type(m) != 0x142) return 0;
            if (despawned(m)) done |= 1u << j;
        }
        if (psx_mod_read_word(0x80066FECu) != (unsigned)popcount8(done)) return 0;
    } else {
        unsigned count[4] = {0};
        for (int i = 0; i < s_count; ++i) {
            const uint32_t m = s_base + i * W_MOBY;
            const unsigned type = moby_type(m);
            /* Ocean removes the twenty unused challenge rings at setup. */
            if (s_level == W_OCEAN && i >= 47) break;
            for (unsigned k = 0; k < 4; ++k) {
                if (type != layout->types[k]) continue;
                if (count[k] >= 8) return 0;
                const unsigned j = k * 8 + count[k]++;
                targets[j] = m;
                if (speedway_scored(m, type)) done |= 1u << j;
                break;
            }
        }
        /* The native controller also removes unused rings on mode changes.
         * Only accept a set of removals confirmed by its score. */
        for (unsigned k = 0; k < 4; ++k) {
            const unsigned category = speedway_category(k);
            if (count[k] != 8 || psx_mod_read_word(0x80069898u + 4 * category) !=
                (unsigned)popcount8((done >> (8 * k)) & 255)) return 0;
        }
    }
    *result = done;
    return 1;
}

static void speedway_hit(uint32_t m, unsigned orb) {
    const unsigned type = moby_type(m);
    const unsigned state = psx_mod_read_byte(m + 0x48);
    /* Update even outside the local activation radius. These actors
     * despawn on collection, including their linked time indicators. */
    psx_mod_write_byte(m + 0x4A, 0xFF);
    switch (type) {
    case 0x142: case 0x2C8:
        if (state == 1 || (orb && state == 2))
            psx_mod_write_byte(m + 0x48, type == 0x142 ? 3 : 2);
        return;
    case 0x143: case 0x208: case 0x28D:
        if (!state) psx_mod_write_byte(m + 0x48, 1);
        return;
    case 0x206: case 0x64:
        m = metro_child(m, type);
        if (!m) return;
        psx_mod_write_byte(m + 0x4A, 0xFF);
        break;
    }
    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
}

/* Elapsed time only advances. A late arrival adopts the oldest live
 * clock, even if the host entered last. Derive remaining time from the
 * local native score so a replay cannot add its bonus twice. */
static void speedway_clock(uint32_t done, int results) {
    const unsigned index = (s_level - W_OCEAN) / 10;
    const uint32_t table = 0x80061920u + index * 0x58;
    const uint32_t controller = s_base + speedways[index].timer * W_MOBY + 0x48;
    unsigned phase = psx_mod_read_byte(controller);
    /* A late join may already have initialized the countdown. */
    if (!results && phase == 1 && !speedway_won() && psx_mod_read_word(table + 0x40)) {
        phase = 2;
        psx_mod_write_byte(controller, phase);
    }
    if (phase != 1 && phase != 2) return;
    unsigned budget = psx_mod_read_word(table + 0x48);
    for (unsigned k = 0; k < 4; ++k) {
        const unsigned category = speedway_category(k);
        const unsigned count = popcount8((done >> (8 * k)) & 255);
        budget += count * psx_mod_read_word(table + 0x20 + 4 * category);
        /* The results screen no longer runs actors. Its native award
         * routine reads the four counters directly on confirmation. */
        if (results) psx_mod_write_word(0x80069898u + 4 * category, count);
    }
    unsigned clock = phase == 2 ? course.elapsed :
        (budget > course.elapsed ? budget - course.elapsed : 0);
    /* Let pending hits run before the controller tests for timeout. */
    if (!results && phase == 1 && done != course.hits && clock < 8) clock = 8;
    psx_mod_write_word(W_RACE_ELAPSED, course.elapsed);
    psx_mod_write_word(W_RACE_CLOCK, clock);
}

static void speedway_tick(int slot, int peers, int results) {
    const unsigned orb = psx_mod_read_byte(0x8006ABF8u) != 0;
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    const unsigned goals = orb ? 20 : 32;
    const uint32_t valid = orb ? 0xFFFFFu : UINT32_MAX;
    uint32_t targets[32], done = 0;
    if (results) {
        done = course_done;
    } else if (!speedway_sample(orb, targets, &done)) {
        course.attempt = 0;
    } else if (!course.attempt || course.out || course.orb != orb || tick < course_tick ||
               (course_done & ~done)) {
        course = (SpeedwayMessage){'R', s_level, orb, 2, s_frame | 0x80000000u};
        memset(course_live, 0, sizeof course_live);
        memset(course_out, 0, sizeof course_out);
        course_sent = 0;
    }
    const int just_out = results && !course.out;
    course.out = results;
    course_tick = tick;
    const int was_won = speedway_won();
    course.hits |= done;
    if (!orb && (!results || just_out)) course.elapsed = psx_mod_read_word(W_RACE_ELAPSED);
    int synchronized = 0;
    unsigned victories = 0;
    uint8_t buf[SPYRO_MP_MSG_MAX];
    int from, len;
    while ((len = spyro_mp_net_recv_msg(buf, sizeof buf, &from)) > 0) {
        if (buf[0] == 'P' && len == W_PROGRESS_LEN) {
            merge_progress(buf);
            victories |= buf[1];
        }
        if (buf[0] == 'B' && len == W_BITS_LEN) merge_bits(buf);
        if (!course.attempt || len != sizeof course || (unsigned)from >= SPYRO_MP_MAX_PLAYERS || from == slot) continue;
        SpeedwayMessage msg;
        memcpy(&msg, buf, sizeof msg);
        if (msg.tag != course.tag || msg.version != course.version || msg.level != s_level ||
            msg.orb != orb || !msg.attempt || (msg.hits & ~valid)) continue;
        /* Require an echo of this visit before accepting queued summaries.
         * A late join can still pick up the ongoing run. */
        if (msg.elapsed > 35999 || msg.out > 1 || course_out[from] == msg.attempt) continue;
        if (results && course.seen[from] != msg.attempt) continue;
        if (!results && course.hits != valid && !msg.out && course.seen[from] != msg.attempt) {
            course.seen[from] = msg.attempt;
        }
        if (msg.seen[slot] != course.attempt) continue;
        if (msg.out) {
            if (course.seen[from] != msg.attempt) continue;
            course_live[from] = 0;
            course_out[from] = msg.attempt;
        } else {
            course_live[from] = s_frame + 60;
        }
        course.hits |= msg.hits;
        if (!orb && msg.elapsed > course.elapsed) course.elapsed = msg.elapsed;
        synchronized = 1;
    }
    /* Process race echoes first so a winner isn't treated as a late join. */
    speedway_merge_victories(victories);
    if (!course.attempt) return;
    int live = 0;
    for (unsigned i = 0; i < SPYRO_MP_MAX_PLAYERS; ++i)
        if (course_live[i] > s_frame) ++live;
    const int finished = course.hits == UINT32_MAX;
    if (!orb && (results || synchronized || live || victories)) speedway_clock(results ? course.hits : done, results);
    speedway_wait(results && live && !finished && psx_mod_read_word(W_RACE_CLOCK));
    if (test_mode_log() && (just_out || (results && !live) || course_done != done ||
        (peers && course_sent != course.hits) || s_frame % 60 == 0)) {
        fprintf(s_test_log, "speedway level=%u tick=%u orb=%u local=%08x shared=%08x time=%u elapsed=%u out=%d live=%d\n",
                s_level, tick, orb, done, course.hits, psx_mod_read_word(W_RACE_CLOCK), course.elapsed, results, live);
    }
    course_done = done;
    if (peers && (just_out || course_sent != course.hits || s_frame % (orb ? 15 : 4) == 0) &&
        spyro_mp_net_send_msg(&course, sizeof course)) course_sent = course.hits;
    if (finished && !was_won) send_progress();
    if (results) {
        if (!course_waiting && !finished) course.attempt = 0;
        return;
    }

    /* Enter the native hit branch. It owns score, time bonuses, linked
     * effects, removal, the last-target transition and the reward. */
    for (unsigned j = 0; j < goals; ++j) {
        if (!(course.hits & ~done & (1u << j))) continue;
        speedway_hit(targets[j], orb);
    }
}
