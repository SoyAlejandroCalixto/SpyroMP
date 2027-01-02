/* Aquaria Towers. The three switches fill the towers for everyone. Each client rebuilds
 * the water from the switches already pressed, also after a reload of its own. */
#include "levels.h"
#include "../actors/actors.h"

#define W_WATER_SWITCH 0x141u
#define W_SUBMARINE 0xA0u
#define W_SUBMARINE_MONEYBAGS 0x149u
#define W_HUNTER_MANTA 0xACu
#define W_MANTA_HUNTER 0x14Eu
#define W_MANTA_TARGET 0x152u
#define W_AQUARIA_BARRIER 0x1C2u
#define W_AQUARIA_KING 0xA4u
#define W_AQUARIA_SEAHORSE 0xA1u
#define W_MOVE_VOLUME 0x8003C310u
#define W_ENABLE_VOLUME 0x800238DCu
#define W_VOLUME_GROUPS 0x800670D4u
#define W_VOLUME_COUNT  0x80067124u
#define W_COLLISION_MESHES 0x800673D4u
#define W_VOLUME_MAX 256u
#define W_AQUARIA_FIRST_FILL 9u
#define W_AQUARIA_THIRD_FILL 11u
#define W_AQUARIA_FINAL_FLOOD 4u
#define W_AQUARIA_FLOOD_CEILING 32768
#define W_AQUARIA_DOCK_SURFACE 14336
#define W_AQUARIA_SWITCH_MASK 0x07u
#define W_GROUND_PROBE 0x8003EE84u
#define W_SWIM_PROBE_RETURN 0x8002D07Cu
#define W_PROBE_RESULTS 0x8006AB70u
#define W_PROBE_HIT_WATER 0x8006ABA4u
#define W_SWIM_PROBE_EXTRA_HEIGHT (0x1000u - 0x264u)
#define W_SWIM_PROBE_DEEP_EXTRA_HEIGHT (0x1C00u - 0x264u)
#define W_AQUARIA_SWIM_ENTRY_RETURN 0x8007BB14u
#define W_WATER_ROOM_MARGIN 0x400
#define W_SET_ACTION 0x800351D8u
#define W_SWIM_UNDERWATER 0x29u
#define W_FALL_ACTION 6u
#define W_SWIM_PURCHASE 0x80064682u
#define W_BUBBLE_TYPE 0x1F8u

typedef struct {
    int32_t min_x, max_x, min_y, max_y;
} WaterFootprint;

static uint32_t s_volume_offset;           /* guest Vec3 passed to the volume mover */
static uint8_t s_water_finished, s_water_applied;
static uint32_t s_water_level_tick;
static uint32_t s_water_surface_ai[2];

static int in_water_room(uint32_t ai, int32_t x, int32_t y, const Player* me);

static void restore_water_volumes(CPUState* cpu, uint32_t ai) {
    const uint32_t groups = psx_mod_read_word(W_VOLUME_GROUPS);
    const uint32_t count = psx_mod_read_word(W_VOLUME_COUNT);
    if (!count || count > W_VOLUME_MAX || !in_ram(groups) || !in_ram(groups + 0x1Cu * count - 1u)) return;
    for (unsigned j = 0; j < 4; ++j) {
        const uint8_t volume = psx_mod_read_byte(ai + 0x05 + j);
        if (volume == UINT8_MAX) continue;
        const int32_t z = (int16_t)rd16(ai + 0x0C + 2 * j);
        psx_mod_write_word(s_volume_offset + 8, (uint32_t)z);
        cpu->a0 = volume;
        cpu->a1 = s_volume_offset;
        g_mp_api->call(cpu, W_MOVE_VOLUME);
    }
    for (unsigned j = 0; j < 4; ++j) {
        const uint8_t group = psx_mod_read_byte(ai + 0x18 + j);
        if (group == UINT8_MAX) continue;
        for (unsigned k = 0; k < count; ++k) {
            const uint32_t entry = groups + 0x1Cu * k;
            if (rd16(entry + 2) != group) continue;
            cpu->a0 = rd16(entry);
            cpu->a1 = 1;
            g_mp_api->call(cpu, W_ENABLE_VOLUME);
        }
    }
}

/* Aquaria uses two-frame collision animations. A repeated start toggles
 * back to the old geometry. Choose the frame from the switches instead. */
static int water_collision_frame(unsigned id, uint8_t completed) {
    const int third = completed & W_AQUARIA_FINAL_FLOOD;
    if (id == 1) return third ? 0 : (completed & 1u) ? 1 : -1;
    if (id == 2) return third ? 0 : (completed & 2u) ? 1 : -1;
    if (id >= 3 && id <= 5 && (completed & 2u)) return 1;
    if ((id == 8 || id == 12) && third) return 1;
    return -1;
}

static void sync_water_collision(uint8_t completed) {
    const uint32_t table = W_ANIM_LISTS + 6u * 8u;
    const uint32_t count = psx_mod_read_word(table), list = psx_mod_read_word(table + 4);
    if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4u * count - 1u)) return;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t entry = psx_mod_read_word(list + 4u * i);
        if (!in_ram(entry) || !in_ram(entry + 3)) continue;
        const int frame = water_collision_frame(psx_mod_read_byte(entry), completed);
        if (frame < 0) continue;
        const uint8_t flags = psx_mod_read_byte(entry + 1);
        if ((flags & 2u) && psx_mod_read_byte(entry + 2) != frame)
            psx_mod_write_byte(entry + 1, (uint8_t)(flags & 0xFCu));
    }
}

static int32_t aquaria_water_plane(void) {
    if (s_water_applied & W_AQUARIA_FINAL_FLOOD) return 0;
    const Player me = { rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8), 0 };
    for (unsigned i = 0; i < sizeof s_water_surface_ai / sizeof s_water_surface_ai[0]; ++i) {
        const uint32_t ai = s_water_surface_ai[i];
        if (!ai || !in_ram(ai + 0x33)) continue;
        const uint32_t guide = psx_mod_read_word(ai + 0x30);
        if (!in_ram(guide) || !in_ram(guide + 0x23)) continue;
        const int32_t z = rd(guide + 0x14);
        if (me.z <= z + 0x264 && in_water_room(ai, rd(guide + 0x0C), rd(guide + 0x10), &me)) return z;
    }
    return 0;
}

/* A player already below the flooded surface can miss the stock downward
 * swim probe. Search above its origin and keep the result only for water. */
static void on_water_probe(CPUState* cpu) {
    const uint32_t point = cpu->a0;
    const int retry = cpu->ra == W_SWIM_PROBE_RETURN && g_base && g_level == W_AQUARIA &&
                      s_water_applied && psx_mod_read_word(W_STATE_ADDR) == 0;
    g_mp_api->base(cpu);
    if (!retry || (cpu->v0 && psx_mod_read_word(W_PROBE_HIT_WATER))) return;

    const CPUState original = *cpu;
    uint32_t results[(W_PROBE_HIT_WATER - W_PROBE_RESULTS) / 4u + 1u];
    for (unsigned i = 0; i < sizeof results / sizeof results[0]; ++i)
        results[i] = psx_mod_read_word(W_PROBE_RESULTS + 4u * i);

    const uint32_t z = psx_mod_read_word(point + 8);
    const uint32_t extra_height = (s_water_applied & 6u)
        ? W_SWIM_PROBE_DEEP_EXTRA_HEIGHT : W_SWIM_PROBE_EXTRA_HEIGHT;
    psx_mod_write_word(point + 8, z + extra_height);
    cpu->a0 = point;
    cpu->a1 = extra_height;
    g_mp_api->base(cpu);
    const uint32_t surface = cpu->v0;
    const int found_water = surface > z && psx_mod_read_word(W_PROBE_HIT_WATER);
    psx_mod_write_word(point + 8, z);
    *cpu = original;
    if (found_water) {
        cpu->v0 = surface;
        return;
    }
    for (unsigned i = 0; i < sizeof results / sizeof results[0]; ++i)
        psx_mod_write_word(W_PROBE_RESULTS + 4u * i, results[i]);

    /* The original mesh leaves gaps at walkable edges of the flooded bay.
     * Supply its water plane to this player probe so buoyancy works there. */
    const int32_t plane = aquaria_water_plane();
    if (plane) {
        cpu->v0 = (uint32_t)plane;
        psx_mod_write_word(W_PROBE_HIT_WATER, 4);
    }
}

static void restore_water_animation(CPUState* cpu, unsigned id, unsigned frame) {
    cpu->a0 = id;
    cpu->a1 = frame;
    cpu->a2 = 0;
    g_mp_api->call(cpu, W_ANIM_FRAME);
    cpu->a0 = id;
    cpu->a1 = 0xFC;
    cpu->a2 = 0;
    g_mp_api->call(cpu, W_ANIM_FN);
}

/* A remote rescue can arrive after this tower left the update radius.
 * Mirror the cleanup at 0x8007D810 using only our own effects and sound. */
static void aquaria_barrier(CPUState* cpu, uint32_t m, uint32_t ai) {
    if (gone_byte(m) || !in_ram(ai) || !in_ram(ai + 0x33)) return;
    const unsigned child = psx_mod_read_word(ai + 0x30);
    if (child >= (unsigned)g_count || !despawned_i(child)) return;
    const CPUState saved = *cpu;
    const uint32_t sound = psx_mod_read_word(ai + 0x24);
    if (sound != UINT32_MAX) {
        cpu->a0 = m;
        cpu->a1 = sound;
        g_mp_api->call(cpu, 0x80050B74u);
        if (cpu->v0) {
            cpu->a0 = sound;
            g_mp_api->call(cpu, 0x80050A40u);
        }
        psx_mod_write_word(ai + 0x24, UINT32_MAX);
    }
    for (unsigned off = 4; off <= 0x18; off += 4) {
        const uint32_t beam = psx_mod_read_word(ai + off);
        if (beam >= g_base + g_count * W_MOBY && in_ram(beam + W_MOBY - 1) &&
            (beam - g_base) % W_MOBY == 0 && !gone_byte(beam) &&
            moby_type(beam) == (off == 0x18 ? 0x1D7 : 0x1C1))
            despawn_spawned(beam);
        psx_mod_write_word(ai + off, 0);
    }
    despawn_spawned(m);
    *cpu = saved;
}

/* Rebuild the native switch pose, terrain playback and collision volumes
 * from the same completed mask, including after a local level reload. */
static uint8_t sync_water_progress(CPUState* cpu) {
    if (g_level != W_AQUARIA) return 0;
    const uint32_t tick = psx_mod_read_word(W_LEVEL_TICK);
    if (tick < s_water_level_tick) s_water_applied = 0;
    s_water_level_tick = tick;
    if (tick < W_ANIM_QUIET) return 0;

    uint32_t mobys[3] = {0}, scripts[3] = {0};
    uint8_t ready = 0, remote_fills = 0;
    int busy = 0;
    for (int i = 0; i < g_count; ++i) {
        const uint32_t m = g_base + (uint32_t)i * W_MOBY;
        if (moby_type(m) == W_AQUARIA_BARRIER) {
            aquaria_barrier(cpu, m, g_ai_ptr[i]);
            continue;
        }
        if (moby_type(m) != W_WATER_SWITCH) continue;
        const uint32_t ai = g_ai_ptr[i];
        if (!in_ram(ai) || !in_ram(ai + 0x27)) continue;
        const unsigned anim = rd16(ai + 0x24);
        if (anim < W_AQUARIA_FIRST_FILL || anim > W_AQUARIA_THIRD_FILL) continue;
        const unsigned index = anim - W_AQUARIA_FIRST_FILL;
        const uint8_t bit = (uint8_t)(1u << index);
        const uint8_t state = psx_mod_read_byte(m + 0x48);
        if (state == 2) s_water_finished |= bit;
        if (state == 1) busy = 1;
        if (!(s_water_finished & bit)) continue;
        if (state == 0) {
            s_water_applied &= (uint8_t)~bit;
            remote_fills |= bit;
        }
        if (state > 2) continue;
        ready |= bit;
        mobys[index] = m;
        scripts[index] = ai;
        if (index < 2) s_water_surface_ai[index] = ai;
    }
    if (busy) return 0;
    const uint8_t dirty = ready & (uint8_t)~s_water_applied;
    if (dirty) {
        const CPUState original = *cpu;
        for (unsigned i = 0; i < 3; ++i) {
            if (!scripts[i]) continue;
            restore_water_volumes(cpu, scripts[i]);
            if (!(dirty & (1u << i))) continue;
            const uint32_t m = mobys[i];
            /* The native exit starts each surface animation at frame 27.
             * The first switch also moves a gate to its final frame 15. */
            if (i == 0 && psx_mod_read_byte(scripts[i] + 1) == 13)
                restore_water_animation(cpu, 13, 14);
            restore_water_animation(cpu, W_AQUARIA_FIRST_FILL + i, 27);
            psx_mod_write_byte(m + 0x3C, 1);
            psx_mod_write_byte(m + 0x3D, 1);
            psx_mod_write_byte(m + 0x3E, 0);
            psx_mod_write_byte(m + 0x3F, 0);
            psx_mod_write_byte(m + 0x40, 0);
            psx_mod_write_byte(m + 0x42, 1);  /* native pressed pose */
            psx_mod_write_byte(m + 0x48, 2);
            psx_mod_write_byte(m + 0x49, 3);
            psx_mod_write_byte(m + 0x4A, 0);
        }
        /* Talking before the last fill consumes the automatic greeting.
         * Offer the new conversation once, even to the button activator. */
        if ((dirty & W_AQUARIA_FINAL_FLOOD) && g_count > 225 &&
            !psx_mod_read_byte(W_TALISMANS + 5)) {
            const uint32_t npc = g_base + 225 * W_MOBY;
            const uint32_t ai = psx_mod_read_word(npc);
            if (moby_type(npc) == W_AQUARIA_SEAHORSE && in_ram(ai) && in_ram(ai + 5) &&
                psx_mod_read_byte(ai + 5) == 0xFF)
                psx_mod_write_byte(ai + 5, 1);
        }
        *cpu = original;
        s_water_applied |= dirty;
    }
    if (ready) sync_water_collision(ready);
    return remote_fills;
}

/* Follow the switch's collision footprints out from its swim entrance.
 * The small margin covers seams and the edge of the yellow bridge. Some
 * switches also change geometry in distant rooms. */
static int in_water_room(uint32_t ai, int32_t x, int32_t y, const Player* me) {
    const uint32_t groups = psx_mod_read_word(W_VOLUME_GROUPS);
    const uint32_t count = psx_mod_read_word(W_VOLUME_COUNT);
    const uint32_t meshes = psx_mod_read_word(W_COLLISION_MESHES);
    if (!count || count > W_VOLUME_MAX || !in_ram(groups) ||
        !in_ram(groups + 0x1Cu * count - 1u) || !in_ram(meshes)) return 0;

    uint8_t linked[256] = {0};
    for (unsigned j = 0; j < 4; ++j) {
        linked[psx_mod_read_byte(ai + 0x18 + j)] = 1;
        if ((int16_t)rd16(ai + 0x0C + 2 * j) > 0)
            linked[psx_mod_read_byte(ai + 0x05 + j)] = 1;
    }
    linked[UINT8_MAX] = 0;

    WaterFootprint room[W_VOLUME_MAX + 1] = { { x, x, y, y } };
    unsigned size = 1;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t entry = groups + 0x1Cu * i;
        const unsigned group = rd16(entry + 2), id = rd16(entry);
        if (group >= sizeof linked || !linked[group] || id >= W_VOLUME_MAX ||
            !in_ram(meshes + 4u * id + 3u)) continue;
        const uint32_t mesh = psx_mod_read_word(meshes + 4u * id);
        if (!in_ram(mesh) || !in_ram(mesh + 0x0Bu)) continue;
        room[size++] = (WaterFootprint){
            (int16_t)rd16(mesh + 0x0A) * 16 - W_WATER_ROOM_MARGIN,
            (int16_t)rd16(mesh + 0x02) * 16 + W_WATER_ROOM_MARGIN,
            (int16_t)rd16(mesh + 0x08) * 16 - W_WATER_ROOM_MARGIN,
            (int16_t)rd16(mesh) * 16 + W_WATER_ROOM_MARGIN,
        };
    }
    /* The prefix of the array is the connected component discovered so far. */
    unsigned connected = 1;
    for (unsigned i = 0; i < connected; ++i) {
        if (me->x >= room[i].min_x && me->x <= room[i].max_x &&
            me->y >= room[i].min_y && me->y <= room[i].max_y) return 1;
        for (unsigned j = connected; j < size; ++j) {
            if (room[i].min_x > room[j].max_x || room[i].max_x < room[j].min_x ||
                room[i].min_y > room[j].max_y || room[i].max_y < room[j].min_y) continue;
            const WaterFootprint adjoining = room[j];
            room[j] = room[connected];
            room[connected++] = adjoining;
        }
    }
    return 0;
}

/* Both pools beside Moneybags retain their native surface at Z 14336
 * after switch 205. The raised dock between them stays dry. */
static int aquaria_submarine_dock(const Player* me) {
    return me->x >= 60000 && me->x <= 82000 && me->y <= 27000;
}

/* A remote fill can leave Spyro well below the surface. Start a dive in
 * place once, then let the usual swimming controls handle surfacing. The
 * final flood has no lower surface and also covers the return window. */
static void sync_underwater(CPUState* cpu, const Player* me, uint8_t remote_fills) {
    if (g_level != W_AQUARIA || !rd16(W_SWIM_PURCHASE) || me->z < 0) return;
    const int flooded = s_water_applied & W_AQUARIA_FINAL_FLOOD;
    if (flooded && me->z >= W_AQUARIA_FLOOD_CEILING) return;
    unsigned action = W_SWIM_UNDERWATER;
    if (flooded && aquaria_submarine_dock(me)) {
        /* A dive carried in from a fully flooded room has no surface
         * plane. Above probe range it otherwise persists in midair. */
        if (me->z <= W_AQUARIA_DOCK_SURFACE + 0x264 ||
            rd(W_SPYRO_ADDR + 0x50) != W_SWIM_UNDERWATER) return;
        action = W_FALL_ACTION;
    } else {
        if (psx_mod_read_word(W_SPYRO_ADDR + 0x58) > 1) return;
        if (!flooded && (!remote_fills || aquaria_water_plane() <= me->z + 0x400)) return;
    }
    const CPUState original = *cpu;
    cpu->a0 = action;
    g_mp_api->call(cpu, W_SET_ACTION);
    *cpu = original;
}

static int aquaria_init(openpete_mod_t* self) {
    void* view = NULL;
    s_volume_offset = g_mp_api->guest_alloc(self, 3 * sizeof(uint32_t), 4, 0, &view);
    if (!s_volume_offset || !view) return -1;
    memset(view, 0, 3 * sizeof(uint32_t));
    if (sharks_init(self) != 0) return -1;
    return g_mp_api->override_addr(self, W_GROUND_PROBE, on_water_probe);
}

static void aquaria_load(void) {
    s_water_applied = 0;
    s_water_level_tick = 0;
    memset(s_water_surface_ai, 0, sizeof s_water_surface_ai);
}

static void aquaria_reset(void) { s_water_finished = 0; }

/* A death can reload Aquaria at the same addresses. The progress lives
 * for the whole visit, while the applied projection belongs to one load. */
static void aquaria_leave(unsigned why) {
    if (why & (LEFT_ROOM | LEFT_LEVEL)) s_water_finished = 0;
}

/* Tower markers have no allocation. Their pointers alias the next
 * ring, manta or guide. A marker update must not reset a local ride. */
static uint32_t aquaria_ai_len(int i, uint32_t m, uint32_t type, uint32_t len) {
    (void)type;
    return i + 1 < g_count && psx_mod_read_word(m) == psx_mod_read_word(m + W_MOBY) ? 0 : len;
}

static void aquaria_scan_actor(int i, uint32_t m, uint32_t ai, uint32_t type, uint32_t len) {
    (void)m;
    if (type == W_HUNTER_MANTA && len >= 0x18) mark_local_links(i, ai, 0x14, 0x14);
}

/* Each barrier owns locally spawned beams. Native cleanup follows
 * those pointers when the shared child disappears. */
static int aquaria_local(int i, uint32_t type) {
    (void)i;
    return type == W_AQUARIA_BARRIER || type == W_AQUARIA_KING || type == W_WATER_SWITCH || type == W_SUBMARINE ||
           type == W_SUBMARINE_MONEYBAGS || type == W_HUNTER_MANTA || type == W_MANTA_HUNTER || type == W_MANTA_TARGET;
}

static int water_anim(uint32_t id) { return (id >= 1u && id <= 5u) || (id >= 8u && id <= 13u); }

static int aquaria_awarded(void) { return psx_mod_read_byte(W_LEVEL_ORBS + 5) & 7; }

static void aquaria_send_events(void) { send_event_bits(s_water_finished); }

static void aquaria_take_events(uint8_t bits) { s_water_finished |= bits & W_AQUARIA_SWITCH_MASK; }

static void aquaria_late_tick(const Tick* t) {
    const uint8_t before = s_water_finished, remote_fills = sync_water_progress(t->cpu);
    if (t->n_others && s_water_finished != before) send_level_events();
    sync_underwater(t->cpu, t->me, remote_fills);
}

/* Share rescues via despawns only. Intermediate phases start a
 * camera, queue King Flippy and release the local controls. */
static unsigned aquaria_send_rule(int i, uint32_t m, uint32_t type, int slot) {
    (void)i;
    (void)m;
    (void)slot;
    return type == W_AQUARIA_SEAHORSE ? SEND_NEVER : 0;
}

static int aquaria_refuse(const Snapshot* s) { return s->type == W_AQUARIA_SEAHORSE; }

static int aquaria_relocation(CPUState* cpu) {
    if (cpu->ra == W_AQUARIA_SWIM_ENTRY_RETURN && spyro_mp_net_my_slot() >= 0) {
        /* Finish the activator's native cutscene at their current position.
         * The shared water physics handles the movement state afterwards. */
        cpu->a0 = W_SPYRO_ADDR;
        cpu->a1 = (uint32_t)psx_mod_read_byte(W_SPYRO_ADDR + 0x0E) << 4;
        cpu->a3 = 0;
    }
    return 0;
}

static int aquaria_talk_check(CPUState* cpu) {
    const uint32_t npc = cpu->a0;
    /* The final seahorse leaves its waiting dialogue only while switch
     * 205 is moving (0x80078F44). Remote fills skip straight to state 2.
     * Mirror the idle transition at 0x8007CF98 and let the next update
     * run the normal talisman conversation and local eligibility check. */
    if (cpu->ra == 0x80078F58u && g_base && g_count > 225 &&
        npc == g_base + 225 * W_MOBY && moby_type(npc) == W_AQUARIA_SEAHORSE &&
        psx_mod_read_byte(npc + 0x48) == 3 && psx_mod_read_byte(g_base + 205 * W_MOBY + 0x48) == 2) {
        psx_mod_write_byte(npc + 0x48, 0);
        const uint8_t anim = psx_mod_read_byte(npc + 0x3D);
        if (anim) {
            psx_mod_write_byte(npc + 0x40, 0x72);
            psx_mod_write_byte(npc + 0x3C, anim);
            psx_mod_write_byte(npc + 0x3E, psx_mod_read_byte(npc + 0x3F));
            psx_mod_write_byte(npc + 0x3D, 0);
            psx_mod_write_byte(npc + 0x3F, 0);
        }
        cpu->v0 = 0;
        return 1;
    }
    /* Only advance an idle Hunter. A local ride and its reward dialogue
     * must finish on their own before a remote win changes the invitation. */
    if (g_base && g_count > 215 && npc == g_base + 215 * W_MOBY &&
        moby_type(npc) == W_MANTA_HUNTER && !psx_mod_read_byte(npc + 0x48) &&
        !psx_mod_read_byte(g_base + 213 * W_MOBY + 0x48)) {
        const uint32_t hunter = psx_mod_read_word(npc);
        const unsigned flags = psx_mod_read_byte(W_LEVEL_ORBS + 5);
        const unsigned round = flags & 4 ? 2 : flags & 2 ? 1 : 0;
        if (in_ram(hunter) && in_ram(hunter + 0x49) && psx_mod_read_byte(hunter + 0x49) < round) {
            psx_mod_write_byte(hunter + 0x49, round);
            psx_mod_write_byte(hunter + 2, round == 2 ? 9 : 10);
        }
    }
    return 0;
}

const LevelModule aquaria_level = {
    .id = W_AQUARIA,
    .bubble = {W_BUBBLE_TYPE, W_BUBBLE_LEN - W_SHOT_HEAD},
    .init = aquaria_init,
    .load = aquaria_load,
    .ai_len = aquaria_ai_len,
    .scan_actor = aquaria_scan_actor,
    .leave = aquaria_leave,
    .reset = aquaria_reset,
    .late_tick = aquaria_late_tick,
    .send_events = aquaria_send_events,
    .take_events = aquaria_take_events,
    .awarded = aquaria_awarded,
    .local_actor = aquaria_local,
    .local_anim = water_anim,
    .send_rule = aquaria_send_rule,
    .refuse = aquaria_refuse,
    .on_relocation = aquaria_relocation,
    .on_talk_check = aquaria_talk_check,
};
