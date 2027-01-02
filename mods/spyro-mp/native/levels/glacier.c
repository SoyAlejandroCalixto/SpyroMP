/* Crystal Glacier. Each draclet can be killed and brought back by a
 * neighbour. Order the two events per actor, retaining the hitter's slot
 * for the last hit. Movement packets must never undo a newer event. */
#include "../world/level.h"

static unsigned glacier_builder_bit(int i) {
    return i == 0 ? 1u : i == 11 ? 2u : i == 12 ? 4u : 0u;
}

enum { ICE_COUNT = 18, ICE_DOWN = 16, ICE_SLOT = 15 };
typedef struct {
    uint8_t tag, level, catapult, rescues;
    uint32_t event[ICE_COUNT];
} GlacierRoom;

static struct {
    GlacierRoom room;
    uint32_t clock, applied[ICE_COUNT], since[ICE_COUNT];
    uint8_t radius[68];
    uint32_t speaking_until[3];
    int reload, dirty, remote_escort;
} ice;

static int glacier_active(void) {
    return g_base && g_level == W_GLACIER && g_count > 67 &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_GLACIER && spyro_mp_net_my_slot() >= 0;
}

static uint32_t glacier_draclet(int k) {
    return g_base + (k == 17 ? 67 : 47 + k) * W_MOBY;
}

static int glacier_step(int i) {
    return i == 6 || i == 15 || i == 18 || i == 19;
}

enum { ICE_BONE, ICE_SPEARS, ICE_SNOW, ICE_FINISHED_SHIFT = 3 };

static int glacier_group(int i) {
    if (glacier_builder_bit(i)) return ICE_BONE;
    if (glacier_step(i)) return ICE_SPEARS;
    return i == 25 || i == 27 || i == 30 ? ICE_SNOW : -1;
}

static int glacier_finished(int group) {
    return ice.room.rescues & (1u << (ICE_FINISHED_SHIFT + group));
}

static int glacier_speaking(int group) {
    return !glacier_finished(group) && g_frame < ice.speaking_until[group];
}

static const uint8_t glacier_builders[] = {0, 6, 11, 12, 15, 18, 19, 25, 27, 30};

/* The low bits are short-lived reservations for a native conversation.
 * The high bits record that the group started building this visit. */
static void glacier_rescues(void) {
    unsigned flags = ice.room.rescues & 0x38;
    for (unsigned j = 0; j < sizeof glacier_builders; ++j) {
        int i = glacier_builders[j], group = glacier_group(i);
        uint32_t m = g_base + i * W_MOBY;
        if (moby_type(m) != 0x61 || gone_byte(m)) continue;
        int state = psx_mod_read_byte(m + 0x48);
        if (state == 20 || state == 21 || (state == 1 && psx_mod_read_byte(m + 0x49)))
            flags |= 1u << group;
        if ((group == ICE_BONE && state >= 22 && state <= 24) ||
            (group == ICE_SPEARS && state >= 30 && state <= 39) ||
            (group == ICE_SNOW && state >= 40 && state <= 49))
            flags |= 1u << (ICE_FINISHED_SHIFT + group);
    }
    if (flags != ice.room.rescues) ice.dirty = 1;
    ice.room.rescues = flags;
}

static int glacier_shared(int i, uint32_t type) {
    return g_level == W_GLACIER && (i == 34 || type == 0x5A || type == 0x61);
}

static int glacier_keep(int i, uint32_t type, uint32_t m, uint32_t ai,
                        const uint8_t* src, int len, int keep) {
    int local = psx_mod_read_byte(m + 0x48), remote = src[0x48];
    if (type == 0x50) {
        /* Only live flight is streamed. Death, reservations, revival and
         * local projectiles belong to each native update. */
        if (local == 3 || remote == 3 || local >= 50 || remote >= 50) return 1;
    }
    if (type == 0x61 && glacier_group(i) >= 0) {
        /* The local dialogue return advances the group phase. A peer can
         * neither start that conversation nor replace its speaker. */
        if (local == 20 || local == 21 || remote == 20 || remote == 21) return 1;
        if (local == 1 && psx_mod_read_byte(m + 0x49)) return 1;
        if (local == 0 && (psx_mod_read_word(m + 0x18) & 0x10000u)) return 1;
        /* After all four thaw the staircase is irreversible. */
        if (local != remote && (local >= 30 || remote >= 30)) return local > remote;
    }
    if (i == 34 && type == 0x5E && len >= 0x14 && in_ram(ai)) {
        uint32_t phase;
        memcpy(&phase, src + W_MOBY + 0x10, sizeof phase);
        uint32_t ours = psx_mod_read_word(ai + 0x10);
        if (phase > 4 || local == 30 || remote == 30 || local == 31 || remote == 31) return 1;
        if (ours != phase) return ours > phase;
    }
    return keep;
}

static uint32_t glacier_last(void) {
    uint32_t last = 0;
    for (int k = 0; k < ICE_COUNT; ++k)
        if (ice.room.event[k] > last) last = ice.room.event[k];
    return last;
}

static int glacier_reward_player(void) {
    if (psx_mod_read_byte(W_LEVEL_ORBS + 11) & 1) return 0;
    uint32_t last = glacier_last();
    return !last || (last & ICE_SLOT) == (unsigned)spyro_mp_net_my_slot();
}

enum { ICE_THAWED = 7, ICE_READY = 8 };

static void glacier_send(void) {
    ice.room.tag = 'V';
    ice.room.level = W_GLACIER;
    if (spyro_mp_net_send_msg(&ice.room, sizeof ice.room)) ice.dirty = 0;
}

static void glacier_receive(const uint8_t* msg) {
    GlacierRoom other;
    memcpy(&other, msg, sizeof other);
    ice.room.rescues |= other.rescues & 0x38;
    for (int group = 0; group < 3; ++group)
        if (other.rescues & (1u << group)) ice.speaking_until[group] = g_frame + 90;
    ice.room.catapult |= other.catapult & ICE_THAWED;
    if (other.catapult == (ICE_THAWED | ICE_READY)) ice.room.catapult |= ICE_READY;
    for (int k = 0; k < ICE_COUNT; ++k) {
        uint32_t event = other.event[k], clock = event >> 5;
        if (!clock || clock > 0x3ffffff || event <= ice.room.event[k]) continue;
        ice.room.event[k] = event;
        if (clock > ice.clock) ice.clock = clock;
    }
}

static void glacier_sample(int slot) {
    glacier_rescues();
    unsigned before = ice.room.catapult;
    static const int crew[] = {0, 11, 12};
    int stacked = 1;
    for (unsigned j = 0; j < 3; ++j) {
        uint32_t m = g_base + crew[j] * W_MOBY;
        int state = psx_mod_read_byte(m + 0x48);
        if (moby_type(m) != 0x61 || gone_byte(m)) { stacked = 0; continue; }
        if ((state >= 1 && state <= 3) || (state >= 20 && state <= 24))
            ice.room.catapult |= glacier_builder_bit(crew[j]);
        if (state != 23 || !psx_mod_read_byte(m + 0x49)) stacked = 0;
    }
    if (stacked) ice.room.catapult |= ICE_READY;
    if (before != ice.room.catapult) ice.dirty = 1;
    if (ice.reload) {
        memset(ice.applied, 0, sizeof ice.applied);
        memset(ice.radius, 0, sizeof ice.radius);
        ice.reload = 0;
    }
    for (int k = 0; k < ICE_COUNT; ++k) {
        uint32_t m = glacier_draclet(k);
        if (moby_type(m) != 0x50 || ice.applied[k] != ice.room.event[k]) continue;
        int state = psx_mod_read_byte(m + 0x48);
        int down = (ice.room.event[k] & ICE_DOWN) != 0;
        /* State 3 is a native flame hit. State 53 starts the return flight.
         * A freshly loaded idle actor is not a revival. */
        if ((!down && state == 3) || (down && state == 53)) {
            ice.room.event[k] = (++ice.clock << 5) | (down ? 0 : ICE_DOWN) | (unsigned)slot;
            ice.applied[k] = ice.room.event[k];
            ice.since[k] = g_frame;
            ice.dirty = 1;
        }
    }
}

/* 0x80040E94 skips a distant actor with a nonnegative update radius.
 * Let a started transition run to its native endpoint even if everyone
 * leaves the area. Keep the override local to this allocation. */
static void glacier_update_radius(int i, int busy) {
    uint32_t addr = g_base + i * W_MOBY + 0x4A;
    uint8_t radius = psx_mod_read_byte(addr);
    if (busy && radius < 128) {
        ice.radius[i] = radius + 1;
        psx_mod_write_byte(addr, 0xFF);
    } else if (!busy && ice.radius[i]) {
        if (radius == 0xFF) psx_mod_write_byte(addr, ice.radius[i] - 1);
        ice.radius[i] = 0;
    }
}

static void glacier_release(uint32_t ai) {
    uint32_t child = psx_mod_read_word(ai + 0x2C);
    uint32_t first = psx_mod_read_word(W_ARRAY_END), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (in_ram(first) && in_ram(limit) && child >= first && child < limit &&
        !((child - first) % W_MOBY) && !gone_byte(child) && moby_type(child) == 0xFB)
        despawn_spawned(child);
    psx_mod_write_word(ai + 0x2C, 0);
    uint32_t link = psx_mod_read_word(ai + 0x48);
    for (int j = 0; j < ICE_COUNT; ++j)
        if (link == glacier_draclet(j) && psx_mod_read_byte(link + 0x48) == 51)
            psx_mod_write_byte(link + 0x48, 50);
    psx_mod_write_word(ai + 0x48, 0);
}

/* Only thaw and assembly are shared. Phase 4 reads the local player,
 * phase 5 disperses the crew after firing. Return them to phase 3. */
static void glacier_catapult(int i, uint32_t m, int state) {
    uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai) || gone_byte(m)) return;
    int ready = ice.room.catapult & ICE_READY;
    uint32_t count = psx_mod_read_word(ai + 0x7C);
    if (!state && (ice.room.catapult & glacier_builder_bit(i))) {
        /* Replaying a thaw must not queue the first rescue conversation
         * or move an observer. Two is its native post-dialogue value. */
        psx_mod_write_byte(ai + 0x46, 1);
        if (in_ram(count) && !psx_mod_read_word(count)) psx_mod_write_word(count, 2);
        /* Native flame handling releases the ice child at AI+80. */
        psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
    }
    /* With no local final dialogue, release the group only once everyone
     * can move. A premature start sends the top builder to an empty spot. */
    if (i == 0 && state == 3 && !glacier_speaking(ICE_BONE) &&
        psx_mod_read_byte(g_base + 11 * W_MOBY + 0x48) == 3 &&
        psx_mod_read_byte(g_base + 12 * W_MOBY + 0x48) == 3 && in_ram(count) &&
        psx_mod_read_word(count) < 3) psx_mod_write_word(count, 3);
    /* Rearming while the bone counts down would lock the rider a second
     * time before the impulse moves them out of the launch polygon. */
    if (ready && (state == 1 || (state == 24 && !psx_mod_read_byte(g_base + 33 * W_MOBY + 0x48)))) {
        psx_mod_write_word(m + 12, 98480);
        psx_mod_write_word(m + 16, 87669);
        psx_mod_write_word(m + 20, 9292 + (i == 0 ? 2 : i == 12 ? 1 : 0) * 680);
        psx_mod_write_byte(ai + 0x44, 3);
        psx_mod_write_byte(m + 0x3C, 3);
        psx_mod_write_byte(m + 0x3D, 3);
        psx_mod_write_byte(m + 0x3E, 0);
        psx_mod_write_byte(m + 0x3F, 0);
        psx_mod_write_byte(m + 0x48, 23);
        psx_mod_write_byte(m + 0x49, 1);
    }
    glacier_update_radius(i, (ice.room.catapult & glacier_builder_bit(i)) &&
        (state < 23 || (state == 23 && !psx_mod_read_byte(m + 0x49))));
}

/* A builder snapshot can skip both the thaw at 0x8007AD10 and the
 * platform spawn at 0x8007C3B0. The children belong to this client.
 * Match by type and parent, never by the sender's allocation order. */
static void glacier_builder_children(void) {
    uint32_t first = psx_mod_read_word(W_ARRAY_END), limit = psx_mod_read_word(W_SPAWN_LIMIT);
    if (!g_cpu || !in_ram(first) || !in_ram(limit) || first != g_base + g_count * W_MOBY) return;
    uint32_t platforms = 0, shells[31] = {0};
    for (uint32_t child = first; child < limit; child += W_MOBY) {
        if (gone_byte(child)) continue;
        uint32_t type = moby_type(child);
        if (type != 0x4B && type != 0xA2) continue;
        unsigned i = psx_mod_read_byte(child + 0x3A);
        if (i > 30) continue;
        uint32_t m = g_base + i * W_MOBY;
        if (moby_type(m) != 0x61 || gone_byte(m)) continue;
        int state = psx_mod_read_byte(m + 0x48);
        if (type == 0x4B) {
            /* States 0 and 7 own intact ice. Leave native shattering
             * (animation 1) alone even if the builder has already left. */
            if (psx_mod_read_byte(child + 0x3D) == 1) continue;
            if ((!state || state == 7) && !shells[i]) {
                shells[i] = child;
                continue;
            }
            despawn_spawned(child);
        } else if (glacier_step(i)) {
            platforms |= 1u << i;
            if (state == 33) psx_mod_write_byte(m + 0x48, 34);
            if (state == 33 || state == 34) {
                uint32_t z = psx_mod_read_word(m + 20) + 600;
                if (psx_mod_read_word(child + 20) != z) psx_mod_write_word(child + 20, z);
            }
        }
    }
    /* A stale nonzero link suppresses native creation in both states 0
     * and 7. A former shell slot may now hold another actor's projectile.
     * Rebuild the link from live children without touching that slot. */
    for (unsigned i = 0; i < sizeof shells / sizeof shells[0]; ++i) {
        uint32_t m = g_base + i * W_MOBY;
        if (moby_type(m) != 0x61 || gone_byte(m)) continue;
        uint32_t ai = psx_mod_read_word(m);
        if (in_ram(ai) && psx_mod_read_word(ai + 0x80) != shells[i])
            psx_mod_write_word(ai + 0x80, shells[i]);
    }
    static const uint8_t steps[] = {6, 15, 18, 19};
    for (unsigned j = 0; j < sizeof steps; ++j) {
        int i = steps[j];
        uint32_t m = g_base + i * W_MOBY;
        if (!(platforms & (1u << i)) && moby_type(m) == 0x61 && psx_mod_read_byte(m + 0x48) == 34)
            psx_mod_write_byte(m + 0x48, 33); /* let native code register collision */
    }
}

/* State 3 only starts walking at phase 2 (0x8007B464/0x8007B484). If the speaker
 * disappeared in phase 1, no native dialogue return can advance it.
 * Leave phase 0 available for the native invitation and take no action
 * during a conversation, a partial thaw or an enemy refreeze. */
static int glacier_released(int group) {
    static const uint8_t steps[] = {6, 15, 18, 19}, snow[] = {25, 27, 30};
    const uint8_t* crew = group == ICE_SPEARS ? steps : snow;
    unsigned count = group == ICE_SPEARS ? sizeof steps : sizeof snow;
    int start = group == ICE_SPEARS ? 30 : 40;
    uint32_t phase = 0;
    int started = glacier_finished(group);
    for (unsigned j = 0; j < count; ++j) {
        uint32_t m = g_base + crew[j] * W_MOBY, ai = psx_mod_read_word(m);
        if (moby_type(m) != 0x61 || !in_ram(ai) || gone_byte(m)) return 0;
        if (!j) phase = ai + 0x8C;
        if (!in_ram(phase) || psx_mod_read_word(ai + 0x7C) != phase) return 0;
        int state = psx_mod_read_byte(m + 0x48);
        if (state == 3) continue;
        if (state < start || state > start + 9) return 0;
        started = 1;
    }
    uint32_t value = psx_mod_read_word(phase);
    if (!started && (!value || glacier_speaking(group))) return 0;
    if (value != 2) psx_mod_write_word(phase, 2);
    return 1;
}

static void glacier_project(int peers) {
    glacier_builder_children();
    int steps = glacier_released(ICE_SPEARS), snow = glacier_released(ICE_SNOW);
    /* A progress packet can arrive before the last actor update. Native
     * dialogue selection reads both the visit and collected masks. */
    uint8_t saved = psx_mod_read_byte(W_LEVEL_ORBS + 11) & 3;
    if (saved) {
        psx_mod_write_byte(0x80067148u, psx_mod_read_byte(0x80067148u) | saved);
        psx_mod_write_byte(0x80066FF0u, psx_mod_read_byte(0x80066FF0u) | saved);
    }
    for (unsigned j = 0; j < sizeof glacier_builders; ++j) {
        int i = glacier_builders[j];
        uint32_t m = g_base + i * W_MOBY;
        if (moby_type(m) != 0x61) continue;
        int state = psx_mod_read_byte(m + 0x48);
        if (glacier_builder_bit(i)) glacier_catapult(i, m, state);
        else glacier_update_radius(i, state == 1 || state == 2 || (state >= 30 && state < 34) ||
                                  (state >= 40 && state < 45) ||
                                  (state == 3 && (glacier_step(i) ? steps : snow)));
    }
    int remaining = 0;
    for (int k = 0; k < ICE_COUNT; ++k) {
        uint32_t m = glacier_draclet(k), event = ice.room.event[k];
        if (moby_type(m) != 0x50) return;
        uint32_t ai = psx_mod_read_word(m);
        if (!in_ram(ai) || gone_byte(m)) continue;
        int state = psx_mod_read_byte(m + 0x48);
        glacier_update_radius(k == 17 ? 67 : 47 + k,
            (event & ICE_DOWN) && state != 50 && state != 51);
        if (!(event & ICE_DOWN)) ++remaining;
        if (event != ice.applied[k]) {
            ice.applied[k] = event;
            ice.since[k] = g_frame;
            if (event & ICE_DOWN) {
                /* Let native flame handling release its own projectile and
                 * reservation. Never copy their pointers from the hitter. */
                if (state < 50 && state != 3)
                    psx_mod_write_word(m + 0x18, psx_mod_read_word(m + 0x18) | 0x10000u);
            } else if (state == 50 || state == 51 || state == 3) {
                /* The launching neighbour owns the ballistic arc. A replica
                 * without that arc resumes at its native landing point. */
                for (int j = 0; j < ICE_COUNT; ++j) {
                    uint32_t other = psx_mod_read_word(glacier_draclet(j));
                    if (in_ram(other) && psx_mod_read_word(other + 0x48) == m)
                        psx_mod_write_word(other + 0x48, 0);
                }
                for (int off = 12; off <= 20; off += 4)
                    psx_mod_write_word(m + off, psx_mod_read_word(ai + off));
                psx_mod_write_word(m + 8, psx_mod_read_word(ai + 0x4C));
                psx_mod_write_byte(m + 0x41, 0);
                psx_mod_write_byte(m + 0x48, 0);
                psx_mod_write_byte(m + 0x4F, 0x7F);
            }
        }
        if ((event & ICE_DOWN) && state != 50 && state != 51 &&
            g_frame - ice.since[k] > 90) {
            /* An offscreen actor may never finish falling. */
            glacier_release(ai);
            psx_mod_write_word(m + 8, 0);
            psx_mod_write_byte(m + 0x48, 50);
            psx_mod_write_word(m + 0x18, 0);
        }
    }
    uint32_t tik = psx_mod_read_word(g_base + 64 * W_MOBY);
    if (!remaining && glacier_last() && in_ram(tik) &&
        !(psx_mod_read_byte(0x80067148u) & 1) && !(psx_mod_read_byte(W_LEVEL_ORBS + 11) & 1))
        psx_mod_write_word(tik + 0x38, 1);
    if (peers && (ice.dirty || ((ice.clock || ice.room.catapult || ice.room.rescues) && g_frame % 30 == 0)))
        glacier_send();
}

static int glacier_local(int i, uint32_t type) {
    /* Initial ice shells are setup mobys, but a refreeze reuses arbitrary
     * slots. Never apply a peer's shell update or despawn by slot. */
    if (i >= g_count && (type == 0x4B || type == 0xA2)) return 1;
    if ((type == 0x61 && glacier_builder_bit(i)) || (type == 0x99 && i == 33)) return 1;
    /* Tik and Tok own local talk queues, camera paths and HUD state. */
    return type == 0xC6 && (i == 64 || i == 65);
}

static int glacier_local_anim(uint32_t id) { return id == 5; }   /* Catapult */

static int glacier_awarded(void) { return psx_mod_read_byte(W_LEVEL_ORBS + 11); }

static void glacier_reload(void) { ice.reload = 1; }

/* The catapult stays as it is for the whole session. */
static void glacier_leave(unsigned why) {
    const uint8_t catapult = why & (LEFT_ROOM | LEFT_FOR_DEMO) ? 0 : ice.room.catapult;
    memset(&ice, 0, sizeof ice);
    ice.room.catapult = catapult;
}

static void glacier_paused(uint32_t state) {
    if (state == 1 && glacier_active()) {
        glacier_rescues();
        if (ice.dirty || g_frame % 30 == 0) glacier_send();
    } else if ((ice.room.catapult || ice.room.rescues) && g_frame % 30 == 0) glacier_send();
}

static int glacier_on_receive(const Packet* p) {
    if (!room_packet(p, W_GLACIER, sizeof(GlacierRoom))) return 0;
    if (glacier_active()) glacier_receive(p->msg);
    return 1;
}

static void glacier_on_sample(const Tick* t) {
    if (glacier_active()) glacier_sample(t->me->slot);
}

static void glacier_tick(const Tick* t) {
    if (!glacier_active()) return;
    const uint32_t george = g_base + 34 * W_MOBY;
    ice.remote_escort = !we_own(t->me, t->others, t->n_others, rd(george + 12), rd(george + 16), rd(george + 20));
    glacier_project(t->n_peers);
}

/* A respawned player can own the old spawn while the survivor has
 * the only advanced path. Publish that path even outside our cell. */
static unsigned glacier_send_rule(int i, uint32_t m, uint32_t type, int slot) {
    (void)m;
    (void)slot;
    if (!glacier_shared(i, type)) return 0;
    return SEND_FAR | (type != 0x5A && g_frame % W_SUMMARY == 0 ? SEND_UNOWNED | SEND_UNCHANGED : 0);
}

static int glacier_on_keep(const Snapshot* s, const Tick* t, int keep) {
    (void)t;
    return glacier_keep(s->index, s->type, s->moby, s->ai, s->src, s->ai_len, keep);
}

static int glacier_moby_word(const Snapshot* s, uint32_t off, uint32_t* word) {
    if (s->type != 0x50 && s->type != 0x5A && s->type != 0x61) return 1;
    if (off == 0x18) return 0;
    if (off != 0x48 || s->type == 0x5A) return 1;
    *word = (*word & ~0xFF0000u) | (psx_mod_read_word(s->moby + off) & 0xFF0000u);
    if (s->type == 0x61 && s->src[0x48] == 1)
        *word &= ~0xFF00u; /* the remote flame must not lock this player */
    return 1;
}

static int glacier_ai_word(const Snapshot* s, int off, uint32_t* word) {
    if (s->type == 0x50 && off >= 0x2C) return 0;
    if (s->type == 0x61) {
        if (off == 0x80) return 0; /* local ice */
        if ((s->index == 6 || s->index == 25) && off == 0x8C) return 0; /* local rescue phase */
        if (off == 0x44 && s->src[0x48] == 1)
            *word |= 0x10000u; /* native automatic check already belongs to the sender */
    }
    return !(s->index == 34 && (off < 0x10 || off == 0x18 || off >= 0x28));
}

/* Tok tests the leopard's distance, not the local player's. Only the
 * escort should start the native camera and the following dialogue. */
static int glacier_distance(CPUState* cpu) {
    if (cpu->ra != 0x8007E62Cu || !glacier_active() || !ice.remote_escort ||
        cpu->a0 != g_base + 65 * W_MOBY + 12 || cpu->a1 != g_base + 34 * W_MOBY + 12) return 0;
    cpu->v0 = 7000;
    return 1;
}

static int glacier_relocation(CPUState* cpu) {
    if (cpu->ra != 0x8007E364u || !glacier_active() || glacier_reward_player()) return 0;
    /* Tik queued the conversation before calling the native zap. */
    const uint32_t ai = psx_mod_read_word(g_base + 64 * W_MOBY);
    if (in_ram(ai)) psx_mod_write_byte(ai + 5, 0);
    return 1;
}

static int glacier_talk_check(CPUState* cpu) {
    const uint32_t npc = cpu->a0;
    if (cpu->ra != 0x8007B3B4u || !glacier_active() || npc < g_base ||
        npc >= g_base + 31 * W_MOBY || (npc - g_base) % W_MOBY) return 0;
    const int group = glacier_group((int)((npc - g_base) / W_MOBY));
    if (group < 0 || (!glacier_speaking(group) && !glacier_finished(group))) return 0;
    cpu->v0 = 0;
    return 1;
}

/* Builder states 20/21 and the automatic request bit are local.
 * The native thaw or successful proximity check owns this request,
 * even if another player last moved the builder. */
static int glacier_allow_dialog(uint32_t moby, int i) {
    return glacier_active() && glacier_group(i) >= 0 && moby_type(moby) == 0x61 &&
           psx_mod_read_byte(moby + 0x48) == 20;
}

const LevelModule glacier_level = {
    .id = W_GLACIER,
    .reload = glacier_reload,
    .leave = glacier_leave,
    .paused = glacier_paused,
    .sample = glacier_on_sample,
    .receive = glacier_on_receive,
    .tick = glacier_tick,
    .awarded = glacier_awarded,
    .local_actor = glacier_local,
    .local_anim = glacier_local_anim,
    .send_rule = glacier_send_rule,
    .keep = glacier_on_keep,
    .moby_word = glacier_moby_word,
    .ai_word = glacier_ai_word,
    .on_distance = glacier_distance,
    .on_relocation = glacier_relocation,
    .on_talk_check = glacier_talk_check,
    .allow_dialog = glacier_allow_dialog,
};
