/* Sunny Beach. Pressure plates run locally on every client. Each player reports the
 * plates its own Spyro stands on, on change and every W_PLATE_REFRESH frames while
 * pressing, and receivers hold those plates down natively (plate_tick):
 *   u8 'X', u8 plate mask (temporary first, then doors 0..2), u16 level, u32 moby array address
 * 'U' carries permanent turtle latches separately, including on late join.
 * The boxes and the chef's rounds have messages of their own. */
#include "../world/level.h"

#define W_PLATE_TYPE  0xBCu        /* Sunny Beach pressure plate */
#define W_MAX_PLATES  8
#define W_PLATE_HOLD  8            /* plate AI +0x14 release delay while a remote player presses */
#define W_PLATE_EXPIRE 30          /* frames a remote press lasts without a refresh */
#define W_PLATE_REFRESH 6
#define W_SPYRO_GROUND 0x8006A134u /* g_Spyro + 0x144: moby the local Spyro stands on */
#define SUNNY_WAVE_HEAD ((int)offsetof(SunnyWave, turtles))
/* The pot reads the challenge flag independently of the chef's schedule.
 * The chef's entry strips do not cover the arena around the pot. */
#define W_SUNNY_CONTEXT 0x80066F30u

/* Only the initiating chef runs the schedule, failure camera and reward.
 * Mirror dynamic turtles by sender index, never by local allocation order. */
typedef struct {
    uint32_t id, pos[3], rot;
    uint8_t state, scale, reserved[2];
} SunnyTurtle;
typedef struct {
    uint8_t tag, level, kind, count; /* kind: 0 round, 1 hit, 2 over, 3 handed to heir */
    uint32_t round, seq;
    uint8_t heir, phase, cursor, reserved;
    int16_t wait, spawn;             /* chef AI +0x48 and +0x4A */
    SunnyTurtle turtles[13];
} SunnyWave;
typedef struct {
    uint8_t tag, level, kind, state;
    uint32_t round, seq, id;
    uint16_t speed, angles, lift;
} SunnyHit;

static const uint8_t sunny_boxes[] = {9,12,13,14,34,37,38};
static struct {
    unsigned mask, rank, winner, complete;
    unsigned remote, until, round, seq, active, sent, camera;
    uint32_t mirrors[13];
    unsigned ids[13], hit[13], last_hit[SPYRO_MP_MAX_PLAYERS];
    uint8_t states[13];
    unsigned phase, cursor, wait, spawn; /* chef's schedule in the round we follow */
    unsigned arena, present;             /* slots around the pot, and in the level */
    unsigned heir, repeat;               /* slot + 1 we handed the round to; copies of that left to send */
    uint8_t handover[1200];
    int handover_len;
} beach;
static uint16_t s_plate_idx[W_MAX_PLATES];
static uint8_t s_plate_bit[W_MAX_PLATES];
static unsigned s_plate_tick;
static uint32_t s_plate_anims;             /* terrain animation ids driven by plates */
static uint8_t s_plate_from[SPYRO_MP_MAX_PLAYERS];
static unsigned s_plate_until[SPYRO_MP_MAX_PLAYERS];

static void restore_sunny_door(uint32_t ai) {
    const uint32_t id = psx_mod_read_word(ai);
    if (id <= 2) resume_door_tracks(id, psx_mod_read_word(ai + 0x20) ? 10 : 0);
}

/* Sunny Beach plates: report which of them our Spyro stands on and hold
 * down the ones another player stands on. The native plate then opens and
 * closes its own door. AI +0x14 is a release delay counted down by the
 * frame delta (0x80037EF0 mode 4), so refreshing it keeps state 1. */
static void plate_tick(int n_others) {
    if (g_level != W_SUNNY || !g_plate_n) return;
    /* A checkpoint can restore the plate in state 1 before the terrain
     * loader resets its tracks. Reapply once after setup, even if the
     * actor never updates because Spyro respawned at the chef. */
    const unsigned tick = psx_mod_read_word(W_LEVEL_TICK);
    if (tick < s_plate_tick) s_plate_tick = 0;
    const int loaded = tick >= W_ANIM_QUIET && s_plate_tick < W_ANIM_QUIET;
    s_plate_tick = tick;
    const uint32_t ground = psx_mod_read_word(W_SPYRO_GROUND);
    const int counts = psx_mod_read_word(W_SPYRO_ADDR + 0x58) != 4;   /* the native test */
    uint8_t mine = 0;
    const uint8_t before = g_plate_latched;
    for (int k = 0; k < g_plate_n; ++k) {
        const uint32_t m = g_base + (uint32_t)s_plate_idx[k] * W_MOBY;
        const uint8_t bit = s_plate_bit[k];
        if (counts && ground == m) mine |= bit;
        if (!(g_plate_permanent & bit)) continue;
        const uint32_t ai = psx_mod_read_word(m);
        if (!in_ram(ai) || !in_ram(ai + 0x18)) continue;
        /* State 1 also means a Spyro is standing here. Only the native
         * +0x18 latch survives a release. Restore it after checkpoint
         * reloads and let the plate drive both terrain tracks locally. */
        if (psx_mod_read_byte(ai + 0x18) == 2) g_plate_latched |= bit;
        else if (g_plate_latched & bit) psx_mod_write_byte(ai + 0x18, 2);
    }
    if (n_others && before != g_plate_latched) send_level_events();
    if (n_others && (mine != g_plate_sent || (mine && g_frame % W_PLATE_REFRESH == 0))) {
        uint8_t msg[8] = { 'X', mine };
        memcpy(msg + 2, &g_level, 2);
        memcpy(msg + 4, &g_base, 4);
        if (spyro_mp_net_send_msg(msg, sizeof msg) || !mine) g_plate_sent = mine;
    }
    uint8_t remote = 0;
    for (int s = 0; s < SPYRO_MP_MAX_PLAYERS; ++s)
        if (s_plate_until[s] > g_frame) remote |= s_plate_from[s];
    for (int k = 0; k < g_plate_n; ++k) {
        const int latched = g_plate_latched & s_plate_bit[k];
        if (!((remote | g_plate_latched) & s_plate_bit[k])) continue;
        const uint32_t m = g_base + (uint32_t)s_plate_idx[k] * W_MOBY, ai = psx_mod_read_word(m);
        if (!in_ram(ai)) continue;
        const int released = psx_mod_read_byte(m + 0x48) == 0;
        if (latched && (loaded || released)) restore_sunny_door(ai);
        if (released) {   /* the native press, without its sound */
            const uint8_t pose = psx_mod_read_byte(m + 0x3D), next = psx_mod_read_byte(m + 0x3F);
            if (pose != 1) {
                psx_mod_write_byte(m + 0x40, 0x72);
                psx_mod_write_byte(m + 0x3D, 1);
                psx_mod_write_byte(m + 0x3F, 0);
                psx_mod_write_byte(m + 0x3C, pose);
                psx_mod_write_byte(m + 0x3E, next);
            }
            psx_mod_write_byte(m + 0x48, 1);
        }
        if (!latched && psx_mod_read_word(ai + 0x14) < W_PLATE_HOLD) psx_mod_write_word(ai + 0x14, W_PLATE_HOLD);
    }
}

static void sunny_vote(unsigned rank, unsigned slot) {
    if (rank > beach.rank || (rank == beach.rank && slot < beach.winner)) {
        beach.rank = rank;
        beach.winner = slot;
    }
}

static void sunny_boxes_tick(unsigned slot, int sample) {
    unsigned before = beach.mask;
    unsigned awarded = psx_mod_read_byte(W_LEVEL_ORBS + 6) & 1;
    for (unsigned j = 0; j < 7; ++j) {
        uint32_t m = g_base + sunny_boxes[j] * W_MOBY;
        if (moby_type(m) != 0xBA) continue;
        if (sample && despawned(m)) beach.mask |= 1u << j;
        if (!sample && !awarded && (beach.mask & (1u << j)) && !psx_mod_read_byte(m + 0x48))
            psx_mod_write_byte(m + 0x48, 1);
    }
    if (awarded) return;
    if (sample && before != beach.mask) sunny_vote(popcount8(beach.mask), slot);
    if (sample && beach.mask && (before != beach.mask || !(g_frame % 20))) {
        uint8_t msg[8] = {'V', W_SUNNY, beach.mask, beach.rank, beach.winner};
        spyro_mp_net_send_msg(msg, sizeof msg);
    }
    if (!sample && beach.mask == 127 && !beach.complete) beach.complete = g_frame;
    if (test_mode_log() && ((sample && before != beach.mask) ||
        (!sample && beach.complete && g_frame - beach.complete == 12))) {
        char line[128];
        snprintf(line, sizeof line, "sunny boxes slot=%u mask=%02x rank=%u finisher=%u",
            slot, beach.mask, beach.rank, beach.winner);
        test_log_line(line);
    }
}

static uint32_t sunny_turtle_ai(uint32_t m) {
    if (!m || m < g_base + g_count * W_MOBY || !in_ram(m + 0x57) ||
        moby_type(m) != 0xB3 || psx_mod_read_byte(m + 0x48) >= 128) return 0;
    uint32_t ai = psx_mod_read_word(m);
    return in_ram(ai) && in_ram(ai + 0x17) && psx_mod_read_word(ai) == g_base + 31 * W_MOBY &&
        !rd16(ai + 14) ? ai : 0;
}

static void sunny_remove(int j) {
    if (sunny_turtle_ai(beach.mirrors[j])) despawn_spawned(beach.mirrors[j]);
    beach.mirrors[j] = beach.ids[j] = beach.hit[j] = 0;
}

static uint32_t sunny_spawn(void) {
    uint32_t fn = psx_mod_read_word(W_SPAWN_FN_PTR), next = psx_mod_read_word(W_SPAWN_NEXT);
    uint32_t limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!in_ram(fn) || !in_ram(next) || !in_ram(limit) ||
        next < psx_mod_read_word(W_ARRAY_END) || next >= limit - W_MOBY) return 0;
    CPUState saved = *g_cpu;
    g_cpu->a0 = 0xB3;
    g_cpu->a1 = g_base + 31 * W_MOBY;
    g_mp_api->call(g_cpu, fn);
    uint32_t m = g_cpu->v0;
    *g_cpu = saved;
    if (!in_ram(m) || !in_ram(m + 0x57) || moby_type(m) != 0xB3) return 0;
    uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai) || !in_ram(ai + 0x17)) return 0;
    psx_mod_write_word(ai, g_base + 31 * W_MOBY);
    wr16(ai + 14, 0);
    psx_mod_write_byte(m + 0x4C, 28);
    psx_mod_write_byte(m + 0x4A, 40);
    return m;
}

static int sunny_hittable(unsigned state) {
    return state <= 1 || state == 4 || state == 5 || state == 11 || state == 15;
}

static unsigned sunny_wave(SunnyWave* wave, unsigned kind) {
    const uint32_t ai = psx_mod_read_word(g_base + 31 * W_MOBY);
    memset(wave, 0, sizeof *wave);
    wave->tag = 'T';
    wave->level = W_SUNNY;
    wave->kind = (uint8_t)kind;
    wave->round = beach.round;
    wave->seq = ++beach.seq;
    wave->phase = (uint8_t)psx_mod_read_word(ai + 0x94);
    wave->cursor = psx_mod_read_byte(ai + 0x42);
    wave->wait = (int16_t)rd16(ai + 0x48);
    wave->spawn = (int16_t)rd16(ai + 0x4A);
    if (kind != 2) for (int i = g_count; i < W_MAX_MOBYS && wave->count < 13; ++i) {
        uint32_t m = g_base + i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (!sunny_turtle_ai(m)) continue;
        SunnyTurtle* t = &wave->turtles[wave->count++];
        t->id = i;
        for (int k = 0; k < 3; ++k) t->pos[k] = psx_mod_read_word(m + 12 + 4*k);
        t->rot = psx_mod_read_word(m + 0x44);
        t->state = psx_mod_read_byte(m + 0x48);
        t->scale = psx_mod_read_byte(m + 0x4F);
    }
    return (unsigned)(SUNNY_WAVE_HEAD + wave->count * (int)sizeof(SunnyTurtle));
}

static void sunny_repeat(void) {
    if (!beach.repeat) return;
    --beach.repeat;
    spyro_mp_net_send_msg(beach.handover, beach.handover_len);
}

/* We die or walk out while someone else is at the pot. The round goes on
 * with them and we follow it. */
static int sunny_yield(int dying) {
    const int me = spyro_mp_net_my_slot();
    const uint32_t chef = g_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
    const unsigned others = me < 0 ? 0 : beach.arena & ~(1u << me);
    if (!beach.active || !others || psx_mod_read_byte(chef + 0x49) || !in_ram(ai) || !in_ram(ai + 0x94)) return 0;
    const unsigned phase = psx_mod_read_word(ai + 0x94);
    if (phase != 2 && phase != 6) return 0;
    unsigned heir = 0;
    while (!(others & (1u << heir))) ++heir;
    SunnyWave wave;
    beach.handover_len = (int)sunny_wave(&wave, 3);
    wave.heir = (uint8_t)(heir + 1);
    memcpy(beach.handover, &wave, sizeof wave);
    beach.repeat = 5; /* messages can get lost */
    beach.active = 0;
    if (dying) return 1; /* the checkpoint brings our chef and turtles back */
    for (int i = g_count; i < W_MAX_MOBYS; ++i) {
        const uint32_t m = g_base + i * W_MOBY;
        if (!in_ram(m + 0x57) || psx_mod_read_byte(m + 0x48) == 0xFF) break;
        if (sunny_turtle_ai(m)) despawn_spawned(m);
    }
    psx_mod_write_byte(ai + 0x43, 0);
    psx_mod_write_word(ai + 0x94, phase - 2);
    psx_mod_write_word(0x80066F30u, 0);
    beach.remote = heir + 1;
    beach.until = g_frame + 90;
    beach.round = beach.seq = 0;
    memset(beach.mirrors, 0, sizeof beach.mirrors);
    memset(beach.ids, 0, sizeof beach.ids);
    memset(beach.hit, 0, sizeof beach.hit);
    return 1;
}

/* The turtles we were shown become ours, with the chef's schedule as it was. */
static void sunny_adopt(void) {
    const uint32_t chef = g_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
    beach.remote = 0;
    if (!in_ram(ai) || !in_ram(ai + 0x94) || (beach.phase != 2 && beach.phase != 6)) return;
    for (int j = 0; j < 13; ++j) {
        const uint32_t m = beach.mirrors[j], a = sunny_turtle_ai(m);
        /* 3 and 13 are already safe. */
        if (a && (beach.states[j] == 3 || beach.states[j] == 13)) sunny_remove(j);
        else if (a) {
            wr16(a + 4, 0);
            wr16(a + 0x0A, 0x28);
            wr16(a + 0x16, 0);
            psx_mod_write_word(m + 0x18, 0);
            psx_mod_write_byte(m + 0x48, 0);
        }
        beach.mirrors[j] = beach.ids[j] = beach.hit[j] = 0;
    }
    psx_mod_write_byte(ai + 0x42, (uint8_t)beach.cursor);
    psx_mod_write_byte(ai + 0x43, 1);
    wr16(ai + 0x48, (uint16_t)beach.wait);
    wr16(ai + 0x4A, (uint16_t)beach.spawn);
    psx_mod_write_word(ai + 0x94, beach.phase);
    psx_mod_write_byte(chef + 0x49, 0);
    psx_mod_write_byte(chef + 0x48, 0);
    psx_mod_write_word(0x80066F30u, 1);
    beach.camera = 0;
}

static void sunny_arena(const Player* me, const SpyroMpPeer* peers, int n) {
    const uint32_t pot = g_base + 39 * W_MOBY;
    beach.arena = beach.present = 0;
    if (g_count <= 41 || moby_type(pot) != 0x125) return;
    for (int i = -1; i < n; ++i) {
        const int slot = i < 0 ? me->slot : peers[i].slot;
        int32_t at[3];
        if (slot < 0 || slot >= SPYRO_MP_MAX_PLAYERS || (i >= 0 && peers[i].cur.level != W_SUNNY)) continue;
        beach.present |= 1u << slot;
        if (i < 0 ? psx_mod_read_word(W_STATE_ADDR) == 3 : peers[i].cur.game_state == 3) continue;
        for (uint32_t c = 0; c < 3; ++c) {
            at[c] = rd(W_SPYRO_ADDR + 4 * c);
            if (i >= 0) memcpy(&at[c], peers[i].cur.block + 4 * c, 4);
        }
        const int64_t dx = (int64_t)at[0] - rd(pot + 12), dy = (int64_t)at[1] - rd(pot + 16);
        if ((int64_t)at[2] - rd(pot + 20) >= -1024 && dx * dx + dy * dy <= (int64_t)12288 * 12288) beach.arena |= 1u << slot;
    }
}

static void sunny_receive(const uint8_t* msg, int len, int from) {
    if (from < 0 || from >= SPYRO_MP_MAX_PLAYERS || g_count <= 41 || len < 4) return;
    if (len == 8 && msg[0] == 'V') {
        if (msg[2] > 127 || !msg[3] || msg[3] > popcount8(msg[2]) || msg[4] >= SPYRO_MP_MAX_PLAYERS) return;
        beach.mask |= msg[2];
        sunny_vote(msg[3], msg[4]);
        return;
    }
    if (msg[0] != 'T') return;
    if (msg[2] == 1 && len == sizeof(SunnyHit)) {
        SunnyHit h;
        memcpy(&h, msg, sizeof h);
        if (!beach.active || h.round != beach.round || h.seq <= beach.last_hit[from] ||
            h.id >= W_MAX_MOBYS || (h.state != 2 && h.state != 4) || h.speed > 200 || h.lift > 300) return;
        beach.last_hit[from] = h.seq;
        uint32_t m = g_base + h.id * W_MOBY, ai = sunny_turtle_ai(m);
        if (!ai || !sunny_hittable(psx_mod_read_byte(m + 0x48))) return;
        wr16(ai + 6, h.speed);
        wr16(ai + 8, h.angles);
        wr16(ai + 10, h.lift);
        psx_mod_write_byte(m + 0x48, h.state);
        return;
    }
    SunnyWave wave;
    if ((msg[2] != 0 && msg[2] != 2 && msg[2] != 3) || len < SUNNY_WAVE_HEAD || msg[3] > 13 ||
        len != SUNNY_WAVE_HEAD + (int)sizeof(SunnyTurtle) * msg[3] ||
        (beach.remote && beach.remote != (unsigned)from + 1)) return;
    memcpy(&wave, msg, len);
    if (beach.active) {
        /* Simultaneous starts can race the first packet. Yield before
         * the first bell rather than running two spawn schedules. */
        if (wave.kind || from >= spyro_mp_net_my_slot() || g_frame - beach.round > 45) return;
        uint32_t chef = g_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
        if (!in_ram(ai) || !in_ram(ai + 0x94)) return;
        psx_mod_write_byte(ai + 0x43, 0);
        psx_mod_write_word(ai + 0x94, psx_mod_read_word(ai + 0x94) == 6 ? 4 : 0);
        psx_mod_write_word(0x80066F30u, 0);
        beach.active = 0;
    }
    if (wave.round < beach.round && beach.remote) return;
    if (beach.remote && wave.round == beach.round && wave.seq <= beach.seq) return;
    if (wave.kind == 2) {
        if (beach.remote && wave.round == beach.round) {
            for (int j = 0; j < 13; ++j) sunny_remove(j);
            beach.remote = 0;
        }
        return;
    }
    if (wave.kind == 3 && (!beach.remote || !wave.heir || wave.heir > SPYRO_MP_MAX_PLAYERS)) return;
    beach.remote = from + 1;
    beach.until = g_frame + 90;
    beach.round = wave.round;
    beach.seq = wave.seq;
    beach.phase = wave.phase;
    beach.cursor = wave.cursor;
    beach.wait = (uint16_t)wave.wait;
    beach.spawn = (uint16_t)wave.spawn;
    for (int j = 0; j < 13; ++j) {
        if (j >= wave.count) { sunny_remove(j); continue; }
        SunnyTurtle* t = &wave.turtles[j];
        if (t->id >= W_MAX_MOBYS) continue;
        if (beach.ids[j] != t->id) sunny_remove(j);
        if (!sunny_turtle_ai(beach.mirrors[j])) beach.mirrors[j] = sunny_spawn();
        uint32_t m = beach.mirrors[j];
        if (!m) continue;
        beach.ids[j] = t->id;
        beach.states[j] = t->state;
        for (int k = 0; k < 3; ++k) psx_mod_write_word(m + 12 + 4*k, t->pos[k]);
        psx_mod_write_word(m + 0x44, t->rot);
        psx_mod_write_byte(m + 0x4F, t->scale);
        /* Never run the jump into the pot (state 12) on a spectator. */
        psx_mod_write_byte(m + 0x48, sunny_hittable(t->state) ? 0 : 6);
    }
    if (wave.kind == 3) {
        if (wave.heir == spyro_mp_net_my_slot() + 1) sunny_adopt();
        else {
            beach.remote = wave.heir;
            beach.round = beach.seq = 0;
        }
    }
}

static void sunny_release_camera(void) {
    if (!beach.camera) return;
    if (!beach.active && psx_mod_read_word(W_SUNNY_CONTEXT) == 1) {
        psx_mod_write_word(W_SUNNY_CONTEXT, 0);
        /* The pot can leave the update list before it clears its mode. */
        if (psx_mod_read_word(0x80067FECu) == 0x13 &&
            psx_mod_read_word(0x80067FF0u) == g_base + 39 * W_MOBY)
            psx_mod_write_word(0x80067FECu, 0);
    }
    beach.camera = 0;
}

static void sunny_camera(void) {
    const uint32_t pot = g_base + 39 * W_MOBY;
    const unsigned prior = beach.camera;
    int inside = 0;
    if (beach.remote && g_frame < beach.until && g_count > 39 &&
        moby_type(pot) == 0x125 && psx_mod_read_byte(pot + 0x48) < 0x80) {
        /* Cover all three spawn lanes, exclude the beach below and leave
         * a margin at the edge so a small step cannot toggle the camera. */
        const int64_t dx = (int64_t)rd(W_SPYRO_ADDR) - rd(pot + 12);
        const int64_t dy = (int64_t)rd(W_SPYRO_ADDR + 4) - rd(pot + 16);
        const int64_t dz = (int64_t)rd(W_SPYRO_ADDR + 8) - rd(pot + 20);
        const int radius = prior ? 13312 : 12288;
        inside = dz >= -1024 && dx * dx + dy * dy <= radius * radius;
    }
    if (inside && !psx_mod_read_word(W_SUNNY_CONTEXT)) {
        psx_mod_write_word(W_SUNNY_CONTEXT, 1);
        beach.camera = 1;
    } else if (!inside) sunny_release_camera();
    if (test_mode_log() && (prior != beach.camera || (beach.remote && g_frame % 60 == 0))) {
        char line[180];
        snprintf(line, sizeof line, "sunny camera remote=%u helper=%u pos=%d,%d,%d context=%u mode=%u target=%08x",
            beach.remote, beach.camera, rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8),
            psx_mod_read_word(W_SUNNY_CONTEXT), psx_mod_read_word(0x80067FECu), psx_mod_read_word(0x80067FF0u));
        test_log_line(line);
    }
}

static void sunny_tick(const Player* me, const SpyroMpPeer* others, int peers) {
    const unsigned slot = (unsigned)me->slot;
    uint32_t chef = g_base + 31 * W_MOBY, ai = psx_mod_read_word(chef);
    if (moby_type(chef) != 0xBB || !in_ram(ai) || !in_ram(ai + 0x94)) return;
    sunny_arena(me, others, peers);
    sunny_repeat();
    /* The player leading the round left the level. */
    if (beach.remote && g_frame >= beach.until && !(beach.present & (1u << (beach.remote - 1))) && (beach.arena & (1u << slot))) {
        if (!(beach.arena & ((1u << slot) - 1))) sunny_adopt();
        else if (g_frame < beach.until + 60) return;
        else sunny_adopt();
    }
    unsigned phase = psx_mod_read_word(ai + 0x94);
    unsigned active = psx_mod_read_byte(ai + 0x43) && (phase == 2 || phase == 6);
    unsigned bits = psx_mod_read_byte(W_LEVEL_ORBS + 6) & 7;
    if (bits) {
        const uint32_t flags[] = {0x80067148u, 0x80066FF0u};
        for (int i = 0; i < 2; ++i)
            psx_mod_write_byte(flags[i], psx_mod_read_byte(flags[i]) | bits);
        if (!active && !psx_mod_read_byte(chef + 0x48)) {
            unsigned next = bits & 4 ? 8 : bits & 2 ? 4 : 0;
            if (phase < next) {
                psx_mod_write_word(ai + 0x94, next);
                psx_mod_write_byte(ai + 0x42, psx_mod_read_byte(ai + 0x40));
                psx_mod_write_byte(ai + 2, next == 4 ? 4 : 3);
            }
        }
    }
    if (beach.remote) {
        /* A second invitation may have been accepted in flight. Do not
         * start a fresh round when the other player's wave ends. */
        if ((phase == 1 || phase == 5) && !psx_mod_read_byte(chef + 0x48))
            psx_mod_write_word(ai + 0x94, phase - 1);
        /* A lost connection takes a while to show. Hold the turtles still
         * until it does, so that the round can go on from here. */
        const int silent = g_frame >= beach.until && g_frame < beach.until + 150 &&
                           (beach.present & (1u << (beach.remote - 1))) && (beach.phase == 2 || beach.phase == 6);
        for (int j = 0; j < 13; ++j) {
            if (g_frame >= beach.until && !silent) { sunny_remove(j); continue; }
            uint32_t m = beach.mirrors[j], a = sunny_turtle_ai(m);
            if (!a) continue;
            if (silent) { psx_mod_write_byte(m + 0x48, 6); continue; }
            if (beach.hit[j]) {
                SunnyHit h = {'T', W_SUNNY, 1, beach.hit[j], beach.round, ++beach.sent,
                    beach.ids[j], rd16(a + 6), rd16(a + 8), rd16(a + 10)};
                spyro_mp_net_send_msg((uint8_t*)&h, sizeof h);
                beach.hit[j] = 0;
            }
            if (psx_mod_read_byte(m + 0x48) != 6) psx_mod_write_byte(m + 0x48, 0);
        }
        if (g_frame >= beach.until && !silent) beach.remote = 0;
        return;
    }
    if (active != beach.active) {
        if (active) {
            beach.round = g_frame;
            beach.seq = 0;
            memset(beach.last_hit, 0, sizeof beach.last_hit);
        }
        beach.active = active;
        if (test_mode_log()) {
            char line[128];
            snprintf(line, sizeof line, "sunny chef slot=%u round=%u phase=%u active=%u cursor=%u",
                slot, beach.round, phase, active, psx_mod_read_byte(ai + 0x42));
            test_log_line(line);
        }
    } else if (!active || !peers || (g_frame & 1)) return;
    SunnyWave wave;
    const unsigned size = sunny_wave(&wave, active ? 0 : 2);
    spyro_mp_net_send_msg((uint8_t*)&wave, (int)size);
}

static void sunny_load(void) {
    memset(&beach, 0, sizeof beach);
    g_plate_n = 0;
    g_plate_permanent = 0;
    s_plate_tick = 0;
    s_plate_anims = 0;
    g_plate_sent = 0;
    memset(s_plate_from, 0, sizeof s_plate_from);
}

/* Keep X bit zero for the original temporary plate. Only plates
 * with a linked turtle can acquire a permanent latch. */
static void sunny_scan_actor(int i, uint32_t m, uint32_t ai, uint32_t type, uint32_t len) {
    (void)m;
    if (type != W_PLATE_TYPE || len < 0x1C || g_plate_n >= W_MAX_PLATES) return;
    const uint32_t anim = psx_mod_read_word(ai);
    if (anim > 3) return;
    const uint8_t bit = anim == 3 ? 1 : (uint8_t)(2u << anim);
    s_plate_bit[g_plate_n] = bit;
    s_plate_idx[g_plate_n++] = (uint16_t)i;
    s_plate_anims |= 1u << anim;
    if (psx_mod_read_word(ai + 0x10)) g_plate_permanent |= bit;
}

static void sunny_reload(void) { s_plate_tick = 0; }

static void sunny_leave(unsigned why) {
    if (why & (LEFT_ROOM | LEFT_LEVEL)) g_plate_latched = 0;
}

static void sunny_reset(void) {
    if (g_base && g_level == W_SUNNY && psx_mod_read_word(W_LEVEL_ADDR) == W_SUNNY) sunny_release_camera();
    g_plate_latched = 0;
}

static void sunny_suspended(const Frame* f, int same) {
    if (g_base && f->level == g_level && f->base == g_base && (!same || g_frame >= beach.until)) sunny_release_camera();
    if (same && f->state == 3) {
        sunny_yield(1);
        sunny_repeat();
    }
}

static int sunny_local(int i, uint32_t type) {
    if (type == 0xBA || type == 0xB3 || i == 41 || i == 15 || i == 31 || i == 39) return 1;
    /* A plate reads only the local Spyro. Remote presses arrive as 'X'. */
    if (type == W_PLATE_TYPE)
        for (int k = 0; k < g_plate_n; ++k)
            if (s_plate_idx[k] == i) return 1;
    return 0;
}

/* Each plate restarts its door every frame while held and reverses it
 * after release. Forwarded starts toggled the other client's door. */
static int sunny_local_anim(uint32_t id) { return id < 32 && (s_plate_anims & (1u << id)); }

static int sunny_awarded(void) { return psx_mod_read_byte(W_LEVEL_ORBS + 6) & 7; }

static void sunny_send_events(void) { send_event_bits(g_plate_latched); }

static void sunny_take_events(uint8_t bits) { g_plate_latched |= bits & g_plate_permanent; }

static void sunny_sample(const Tick* t) {
    sunny_boxes_tick((unsigned)t->me->slot, 1);
    sunny_tick(t->me, t->peers, t->n_peers);
}

static int sunny_on_receive(const Packet* p) {
    const uint8_t* msg = p->msg;
    if (p->len >= 2 && msg[1] == W_SUNNY && (msg[0] == 'V' || (p->tick && msg[0] == 'T'))) {
        sunny_receive(msg, p->len, p->from);
        return 1;
    }
    if (p->len != 8 || msg[0] != 'X') return 0;
    if (same_level(msg) && p->from >= 0 && p->from < SPYRO_MP_MAX_PLAYERS) {
        s_plate_from[p->from] = msg[1];
        s_plate_until[p->from] = g_frame + W_PLATE_EXPIRE;
    }
    return 1;
}

static void sunny_late_tick(const Tick* t) {
    plate_tick(t->n_others);
    sunny_boxes_tick((unsigned)t->me->slot, 0);
    sunny_camera();
}

static int sunny_here(void) { return g_base && psx_mod_read_word(W_LEVEL_ADDR) == W_SUNNY; }

static int sunny_action(CPUState* cpu) {
    if (beach.remote && (cpu->ra == 0x8007AACCu || cpu->ra == 0x8007AC10u))
        for (int j = 0; j < 13; ++j)
            if (beach.mirrors[j] == cpu->s3) beach.hit[j] = cpu->ra == 0x8007AACCu ? 4 : 2;
    return 0;
}

static int sunny_area_check(CPUState* cpu) {
    if (!sunny_here()) return 0;
    if (cpu->ra == 0x8007CFECu || cpu->ra == 0x8007D004u) {
        /* Walking out loses the round. With someone else at the pot it
         * goes on with them. */
        g_mp_api->base(cpu);
        if (cpu->v0 && sunny_yield(0)) cpu->v0 = 0;
        return 1;
    }
    if (cpu->ra != 0x8007CF84u && cpu->ra != 0x8007CF9Cu) return 0;
    if (beach.remote && g_frame < beach.until) {
        cpu->v0 = 0;
        return 1;
    }
    const uint32_t ai = psx_mod_read_word(g_base + 31 * W_MOBY);
    g_mp_api->base(cpu);
    if (cpu->v0 && in_ram(ai) && in_ram(ai + 0x94)) {
        /* The two rounds share a schedule. Reset before the first
         * native countdown, including after a checkpoint restore. */
        const unsigned phase = psx_mod_read_word(ai + 0x94);
        if (phase == 1 || phase == 5) {
            psx_mod_write_byte(ai + 0x42, phase == 5 ? psx_mod_read_byte(ai + 0x40) : 0);
            psx_mod_write_word(ai + 0x48, 0);
        }
    }
    return 1;
}

/* Group 1 is queried before Gromit's zap, potentially in
 * the same update as the last break. Wait for concurrent claims to settle. */
static int sunny_group_count(CPUState* cpu) {
    if (cpu->ra != 0x8007C418u || cpu->a0 != 1 || !sunny_here()) return 0;
    g_mp_api->base(cpu);
    if (cpu->v0) return 1;
    if (psx_mod_read_byte(W_LEVEL_ORBS + 6) & 1) {
        /* Progress may have arrived after the previous local tick. */
        psx_mod_write_byte(0x80067148u, psx_mod_read_byte(0x80067148u) | 1);
    } else if (!beach.complete || g_frame - beach.complete < 12 ||
               beach.winner != (unsigned)spyro_mp_net_my_slot()) cpu->v0 = 1;
    return 1;
}

static int sunny_talk_check(CPUState* cpu) {
    const uint32_t npc = cpu->a0;
    if (!g_base) return 0;
    const int chef = npc == g_base + 31 * W_MOBY && beach.remote && g_frame < beach.until;
    const int gromit = npc == g_base + 41 * W_MOBY && beach.mask == 127 &&
        beach.winner != (unsigned)spyro_mp_net_my_slot() && !(psx_mod_read_byte(W_LEVEL_ORBS + 6) & 1);
    if (!chef && !gromit) return 0;
    cpu->v0 = 0;
    return 1;
}

const LevelModule sunny_level = {
    .id = W_SUNNY,
    .load = sunny_load,
    .scan_actor = sunny_scan_actor,
    .reload = sunny_reload,
    .leave = sunny_leave,
    .reset = sunny_reset,
    .suspended = sunny_suspended,
    .sample = sunny_sample,
    .receive = sunny_on_receive,
    .late_tick = sunny_late_tick,
    .send_events = sunny_send_events,
    .take_events = sunny_take_events,
    .awarded = sunny_awarded,
    .local_actor = sunny_local,
    .local_anim = sunny_local_anim,
    .on_action = sunny_action,
    .on_area_check = sunny_area_check,
    .on_group_count = sunny_group_count,
    .on_talk_check = sunny_talk_check,
};
