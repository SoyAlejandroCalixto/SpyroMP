/* Idol Springs. Foremen, platforms, fish and idols share their progress. The camera,
 * the zap and the reward belong to the player who finished each challenge. */
#include "../world/level.h"

#define W_IDOL_FISH   0x19Fu
#define W_FISH_AI     0x30u
#define W_IDOL_FLAGS  0x8006ABF8u
#define W_MOUTH       224
#define W_FOREMAN     267
/* The room exchanges completed stages and fish tallies. The camera, NPC
 * dialogue and terrain animation 8 advance on their own native clocks.
 * The lowest connected slot in the level resolves simultaneous catches. */
#define IDOL_BYTES 24

static int s_local_finish;
static unsigned s_dancers;
static uint8_t s_remote_break[W_MAX_MOBYS];
static struct {
    uint32_t fish_dialog, tile, reward_npc;
    uint32_t jump_slot;
    unsigned stages, active, last_sync, leader, last_owner;
    int school;
    unsigned swallowed[W_MAX_MOBYS];
    unsigned hit_tick, hit_index;
    uint8_t final_throw;
    unsigned last_hit[SPYRO_MP_MAX_PLAYERS];
    unsigned yellow, fish, sequence, tile_tick, reward_tick;
    unsigned launched[W_MAX_MOBYS];
    unsigned gates;
    unsigned captive, freed;   /* bits 0-4: workers 204-208, see idol_free_workers */
} s_puzzle;

static int idol_recent(unsigned tick, unsigned limit) {
    return tick && g_frame - tick <= limit;
}

/* These calls are inside the native action branches. A received moby
 * snapshot can advance the puzzle without executing the local action. */
static int idol_action(CPUState* cpu) {
    if (g_base && g_level == W_IDOL && psx_mod_read_word(W_LEVEL_ADDR) == W_IDOL) {
        const uint32_t m = cpu->s3;
        const unsigned idx = (m - g_base) / W_MOBY;
        if (idx < (unsigned)g_setup && m == g_base + idx * W_MOBY) {
            switch (cpu->ra) {
            case 0x800827DCu: { /* Local step toggled three yellow platforms. */
                int all = 1;
                for (int i = 0; i < g_setup; ++i) {
                    uint32_t tile = g_base + (unsigned)i * W_MOBY;
                    if (moby_type(tile) != 0x1E5) continue;
                    uint32_t ai = psx_mod_read_word(tile);
                    if (!in_ram(ai) || !psx_mod_read_byte(ai)) { all = 0; break; }
                }
                s_puzzle.yellow = all ? g_frame : 0;
                break;
            }
            case 0x8008128Cu: /* Native flame contact before the flight. */
                s_puzzle.launched[idx] = g_frame;
                if (getenv("SPYRO_MP_IDOL_LOG"))
                    g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol launch slot=%d school=%d fish=%u",
                                  spyro_mp_net_my_slot(), s_puzzle.school, idx);
                break;
            case 0x800819F0u: { /* Same fish reached the mouth. */
                const uint32_t ai = cpu->s4;
                if (!in_ram(ai)) break;
                const int mine = idol_recent(s_puzzle.launched[idx], 180);
                const unsigned colour = rd16(cpu->s1);
                /* The same flight can reach the mouth on both simulations.
                 * Only the level leader commits the score and penalty. */
                if (colour < 6 && (s_puzzle.leader != (unsigned)spyro_mp_net_my_slot() ||
                    idol_recent(s_puzzle.swallowed[idx], 45))) {
                    uint32_t tally = ai + 2 * colour;
                    if (rd16(tally)) wr16(tally, rd16(tally) - 1);
                }
                if (!mine) {
                    s_puzzle.swallowed[idx] = g_frame;
                    break;
                }
                s_puzzle.hit_tick = g_frame;
                s_puzzle.hit_index = idx;
                s_puzzle.last_owner = (unsigned)spyro_mp_net_my_slot();
                s_puzzle.swallowed[idx] = g_frame;
                unsigned score = 0;
                for (unsigned i = 0; i < 4; ++i)
                    score += rd16(ai + 2 * i);
                const unsigned goal = rd16(ai + 0x10);
                s_puzzle.fish = goal && score >= goal && !psx_mod_read_word(ai + 8) &&
                    idol_recent(s_puzzle.launched[idx], 180) ? g_frame : 0;
                s_puzzle.launched[idx] = 0;
                break;
            }
            }
        }
    }
    return 0;
}

/* Sample before applying packets. The overlay checks this same contact
 * pointer at 0x80082B1C and enters phase 1 on a tile press. */
static void idol_contacts(void) {
    if (s_puzzle.fish_dialog && psx_mod_read_byte(s_puzzle.fish_dialog + 0x48) != 2)
        s_puzzle.fish_dialog = 0;
    const uint32_t m = psx_mod_read_word(W_SPYRO_ADDR + 0x144);
    if (m < g_base || (m - g_base) % W_MOBY || (m - g_base) / W_MOBY >= (unsigned)g_setup ||
        moby_type(m) < 0x223 || moby_type(m) > 0x228 || psx_mod_read_byte(m + 0x48) != 1) return;
    s_puzzle.tile = m;
    s_puzzle.tile_tick = g_frame;
    const uint32_t ai = psx_mod_read_word(m);
    if (!in_ram(ai)) return;
    const unsigned idx = psx_mod_read_word(ai + 4);
    if (idx >= (unsigned)g_setup) return;
    const uint32_t board = psx_mod_read_word(g_base + idx * W_MOBY);
    if (!in_ram(board)) return;
    for (unsigned off = 0; off < 12; off += 4)
        if (psx_mod_read_word(board + off) != 0x00010001u) return;
    s_puzzle.sequence = g_frame;
}

static int idol_relocation(CPUState* cpu) {
    int local;
    uint32_t npc = cpu->s3;
    switch (cpu->ra) {
    case 0x8007EC00u: /* Supercharge reward, queued at 0x8007EB70. */
        local = s_local_finish;
        npc = cpu->s0;
        break;
    case 0x8007F7DCu: /* The NPC resumes after accepting the fishing challenge. */
        local = s_puzzle.fish_dialog == npc;
        s_puzzle.fish_dialog = 0;
        return local;
    case 0x8007F3E0u:
        if (!in_ram(cpu->s2)) return 0;
        if (psx_mod_read_byte(cpu->s2) == 3) {
            local = idol_recent(s_puzzle.yellow, 120);
            s_puzzle.yellow = 0;
        } else {
            local = idol_recent(s_puzzle.fish, 180) || s_puzzle.final_throw;
            s_puzzle.fish = 0;
            s_puzzle.final_throw = 0;
        }
        break;
    case 0x80082E70u:
        local = s_puzzle.tile == cpu->s3 && idol_recent(s_puzzle.tile_tick, 90);
        s_puzzle.tile = 0;
        npc = cpu->s0;
        break;
    case 0x8007FA94u:
        local = idol_recent(s_puzzle.sequence, 900);
        s_puzzle.sequence = 0;
        npc = cpu->s0;
        break;
    default: return 1;
    }
    if (local) {
        s_puzzle.reward_npc = npc;
        s_puzzle.reward_tick = g_frame;
    } else if (in_ram(npc) && in_ram(psx_mod_read_word(npc))) {
        /* The overlay queued forced conversation immediately before the move. */
        psx_mod_write_byte(psx_mod_read_word(npc) + 5, 0);
    }
    return local;
}

/* All swimmers use one jump reservation. Elect one nearby simulator for
 * the whole pool, independent of which side a moving fish passes on. */
static int idol_school(const Player* me, const Player* others, int n) {
    if (g_count <= W_MOUTH) return me->slot;
    const uint32_t m = g_base + W_MOUTH * W_MOBY;
    const int32_t x = rd(m + 12), y = rd(m + 16), z = rd(m + 20);
    int slot = me->slot;
    int64_t best = INT64_MAX;
    for (int i = -1; i < n; ++i) {
        const Player* p = i < 0 ? me : &others[i];
        const int64_t d = dist2(p, x, y, z);
        /* Treat everyone at the pool as tied to avoid constant handoffs. */
        const int64_t rank = d <= 9000LL * 9000 ? 0 : d;
        if (rank < best || (rank == best && p->slot < slot)) {
            best = rank;
            slot = p->slot;
        }
    }
    return slot;
}

static int idol_flight(unsigned phase) { return phase == 5 || phase == 6; }

static int idol_send_fish(unsigned idx, unsigned phase, int slot) {
    return idol_flight(phase) ? idol_recent(s_puzzle.launched[idx], 180)
                              : slot == s_puzzle.school;
}

static int idol_accept_fish(unsigned idx, uint32_t m, unsigned incoming, int from, int slot) {
    const unsigned phase = psx_mod_read_byte(m + 0x48);
    /* The overlay consumes local flame contact at 80081194 next update.
     * Do not erase it with a swimmer snapshot or replay another Spyro's hit. */
    if (phase == 4 && (psx_mod_read_word(m + 0x18) & 0x10000)) return 0;
    if (!idol_flight(incoming)) return from == s_puzzle.school && !idol_flight(phase);
    if (idol_recent(s_puzzle.swallowed[idx], 45)) return 0;
    if (idol_flight(phase) && idol_recent(s_puzzle.launched[idx], 180)) {
        if (slot < from) return 0;
        s_puzzle.launched[idx] = 0;
    }
    return 1;
}

static uint32_t idol_mouth(void) {
    const uint32_t m = g_base + W_MOUTH * W_MOBY;
    if (g_level != W_IDOL || !g_base || g_count <= 269 || moby_type(m) != 0x404 ||
        !in_ram(psx_mod_read_word(m)) || rd16(psx_mod_read_word(m) + 0x10) != 10) return 0;
    return m;
}

static void idol_receive(const uint8_t* msg, int from, int slot) {
    const uint32_t m = idol_mouth();
    if (!m || from < 0 || from >= SPYRO_MP_MAX_PLAYERS || from == slot) return;
    const uint32_t ai = psx_mod_read_word(m);
    uint32_t serial, hit;
    uint16_t idx;
    memcpy(&serial, msg + 4, 4);
    memcpy(&hit, msg + 8, 4);
    memcpy(&idx, msg + 12, 2);
    unsigned stages = msg[2] & 7;
    /* Let the last thrower's native NPC observe 99 before committing the
     * stage flag. Writing it early skips the vanilla reward relocation. */
    if ((unsigned)from == s_puzzle.leader && msg[23] == slot && msg[20] == 99 &&
        !(s_puzzle.stages & 2) && idol_recent(s_puzzle.hit_tick, 180))
        s_puzzle.final_throw = 1;
    if (s_puzzle.final_throw) stages &= ~2u;
    s_puzzle.stages |= stages;
    s_puzzle.active |= msg[3] & 1;
    s_puzzle.gates |= (msg[3] >> 1) & 0x1Fu;
    if ((unsigned)from == s_puzzle.leader) {
        if (s_puzzle.last_sync && (int32_t)(serial - s_puzzle.last_sync) <= 0) return;
        s_puzzle.last_sync = serial;
        if (msg[20] > 2 && msg[20] != 99) return;
        for (int i = 0; i < 6; ++i) if (msg[14+i] > 10) return;
        for (int i = 0; i < 6; ++i) {
            wr16(ai + 2*i, msg[14+i]);
        }
        psx_mod_write_byte(m + 0x49, msg[20]);
        wr16(ai + 0x0C, msg[21]);
        wr16(ai + 0x12, msg[22]);
        if (msg[20] == 99 && psx_mod_read_byte(m + 0x48)) {
            /* The vanilla completion path stops the controller before
             * the next update can treat 99 as a request to restart. */
            psx_mod_write_byte(m + 0x48, 0);
            wr16(ai + 0xE, 0);
        }
    } else if ((unsigned)slot == s_puzzle.leader && hit && hit != s_puzzle.last_hit[from] &&
               idx < g_count && s_puzzle.active && !(s_puzzle.stages & 2)) {
        s_puzzle.last_hit[from] = hit;
        const uint32_t fish = g_base + idx * W_MOBY, p = psx_mod_read_word(fish);
        if (moby_type(fish) != W_IDOL_FISH || !in_ram(p) || rd16(p) >= 6) return;
        const uint32_t tally = ai + 2 * rd16(p);
        if (!idol_recent(s_puzzle.swallowed[idx], 45) && rd16(tally) < 10)
            wr16(tally, rd16(tally) + 1);
        s_puzzle.swallowed[idx] = g_frame;
        s_puzzle.last_owner = (unsigned)from;
    }
}

static void idol_unlock(CPUState* cpu, unsigned index) {
    const uint32_t m = g_base + index * W_MOBY;
    if (moby_type(m) != 0x124 || psx_mod_read_byte(m + 0x48) != 0x60 ||
        psx_mod_read_byte(m + 0x49)) return;
    /* Native foreman hand-off at 0x8007F464. Restore its spatial link too. */
    psx_mod_write_byte(m + 0x4C, 0x20);
    psx_mod_write_byte(m + 0x48, 0);
    CPUState saved = *cpu;
    cpu->a0 = m;
    cpu->a1 = 1;
    g_mp_api->call(cpu, 0x80041538u);
    *cpu = saved;
}

static void idol_check_mouth(CPUState* cpu) {
    /* A stopped animation at frame zero is closed. Restart it once via
     * the native terrain path so meshes and collision advance together. */
    const uint32_t table = W_ANIM_LISTS + 6 * 8;
    const uint32_t count = psx_mod_read_word(table), list = psx_mod_read_word(table + 4);
    if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4 * count - 1)) return;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t entry = psx_mod_read_word(list + 4 * i);
        if (!in_ram(entry) || !in_ram(entry + 3) || psx_mod_read_byte(entry) != 8) continue;
        if ((psx_mod_read_byte(entry + 1) & 2) && !psx_mod_read_byte(entry + 2)) {
            CPUState saved = *cpu;
            cpu->a0 = 8;
            cpu->a1 = 0xFC;
            cpu->a2 = 0;
            g_mp_api->call(cpu, W_ANIM_FN);
            *cpu = saved;
        }
        return;
    }
}

/* A missed landing never times out in the overlay. Return only a fish
 * already falling below its destination to the native landing check.
 * The next update advances the route, releases audio and enters phase 3. */
static void idol_recover_jump(uint32_t fish) {
    const uint32_t ai = psx_mod_read_word(fish);
    if (!in_ram(ai) || !in_ram(ai + W_FISH_AI - 1) ||
        psx_mod_read_word(ai + 0x10) != s_puzzle.jump_slot) return;
    const uint32_t route = psx_mod_read_word(ai + 4), point = psx_mod_read_word(ai + 0xC);
    if (route != s_puzzle.jump_slot + 4 || !in_ram(route) || point >= rd16(route)) return;
    const uint32_t target = route + 12 + 16 * point;
    if (!in_ram(target) || !in_ram(target + 11)) return;
    const int32_t z = (int32_t)psx_mod_read_word(fish + 0x14);
    const int32_t goal = (int32_t)psx_mod_read_word(target + 8);
    if ((int64_t)z >= (int64_t)goal - 0x1000 ||
        (z >= 0 && (int16_t)rd16(ai + 0x18) >= 0)) return;
    for (unsigned off = 0; off < 12; off += 4)
        psx_mod_write_word(fish + 12 + off, psx_mod_read_word(target + off));
    wr16(ai + 0x16, 0);
    wr16(ai + 0x18, 0);
    if (getenv("SPYRO_MP_IDOL_LOG"))
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol recovered fish=%u z=%d waypoint=%u",
                      (fish - g_base) / W_MOBY, z, point);
}

/* A second start closes an open gate. Replicate openings, never toggles.
 * The workers can swap assignments, so read their current animation IDs.
 * A finished worker also recovers a closed gate after a missed transition. */
static void idol_gates(CPUState* cpu) {
    unsigned finished = 0;
    for (unsigned i = 204; i <= 208; ++i) {
        const uint32_t worker = g_base + i * W_MOBY;
        if (moby_type(worker) != 0x11C || psx_mod_read_byte(worker + 0x48) != 0x5F) continue;
        const uint32_t ai = psx_mod_read_word(worker);
        if (!in_ram(ai) || (ai & 3) || !in_ram(ai + 0x13)) continue;
        const unsigned id = psx_mod_read_word(ai + 0x10);
        if (id < 5) finished |= 1u << id;
    }
    s_puzzle.gates |= finished;
    const uint32_t table = W_ANIM_LISTS + 6 * 8;
    const unsigned count = psx_mod_read_word(table);
    const uint32_t list = psx_mod_read_word(table + 4);
    if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4 * count - 1)) return;
    for (unsigned i = 0; i < count; ++i) {
        const uint32_t e = psx_mod_read_word(list + 4 * i);
        if (!in_ram(e) || !in_ram(e + 3)) continue;
        const unsigned id = psx_mod_read_byte(e);
        if (id >= 5) continue;
        const unsigned bit = 1u << id;
        if (!(psx_mod_read_byte(e + 1) & 2) || psx_mod_read_byte(e + 2)) {
            s_puzzle.gates |= bit;
            continue;
        }
        if (!(s_puzzle.gates & bit)) continue;
        /* Native restore at 0x8007A900 resumes at frame 13. Each mesh
         * and collision track advances to its own stop (14 or 15). */
        const CPUState saved = *cpu;
        cpu->a0 = id;
        cpu->a1 = 0xFC;
        cpu->a2 = 0;
        g_mp_api->call(cpu, W_ANIM_FN);
        if (finished & bit) {
            cpu->a0 = id;
            cpu->a1 = 13;
            cpu->a2 = 0;
            g_mp_api->call(cpu, W_ANIM_FRAME);
        }
        *cpu = saved;
    }
}

/* An idol frees its worker by writing 10 to the worker's +0x49, once, in the
 * game that reads the hit (type 0x126, 0x8007FC40) or ends the death (0x11D,
 * 0x8007C35C and 0x8007CC98). Everyone else only receives the dying idol. When
 * another player is closer to the worker, their copy never gets the signal and
 * their snapshots undo it for the attacker: state 7 holds him for ever.
 * Repeat the signal here until the worker leaves. A worker whose gate is
 * already open takes the native restore (state 0x60). */
static void idol_free_workers(void) {
    for (unsigned k = 0; k < 5; ++k) {
        const unsigned bit = 1u << k;
        const uint32_t worker = g_base + (204 + k) * W_MOBY;
        const uint32_t ai = psx_mod_read_word(worker);
        if (moby_type(worker) != 0x11C || gone_byte(worker) || !in_ram(ai) || (ai & 3) || !in_ram(ai + 0x13)) continue;
        const uint32_t index = psx_mod_read_word(ai), id = psx_mod_read_word(ai + 0x10);
        if (index >= (uint32_t)g_count || id >= 5) continue;
        const uint32_t idol = g_base + index * W_MOBY;
        const int gone = gone_byte(idol);
        if (!gone && !(moby_type(idol) == 0x126 && psx_mod_read_byte(idol + 0x48) == 4)) {
            s_puzzle.captive |= bit;
            s_puzzle.freed &= ~bit;
            continue;
        }
        const unsigned state = psx_mod_read_byte(worker + 0x48);
        if (state >= 0x59 && state != 0x63) {   /* on his way, or done */
            s_puzzle.captive &= ~bit;
            continue;
        }
        /* Idle beside an idol that was already gone on load: 0x8007A7A8 restores him. */
        if (!state && (!(s_puzzle.captive & bit) || (s_puzzle.gates & (1u << id)))) continue;
        if (s_puzzle.gates & (1u << id)) {
            if (!gone) continue;
            psx_mod_write_byte(worker + 0x49, 0);
            psx_mod_write_byte(worker + 0x48, 0x60);
        } else {
            psx_mod_write_byte(worker + 0x49, 10);
        }
        if (!(s_puzzle.freed & bit))
            g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol worker %u freed: state=%x idol=%u gone=%d gates=%02x",
                          204 + k, state, index, gone, s_puzzle.gates);
        s_puzzle.freed |= bit;
    }
}

static void idol_sync(CPUState* cpu, int slot) {
    const uint32_t m = idol_mouth();
    if (!m) return;
    idol_gates(cpu);
    idol_free_workers();
    const uint32_t ai = psx_mod_read_word(m);
    for (unsigned i = 0; i < 3; ++i)
        if (psx_mod_read_byte(W_IDOL_FLAGS + i)) s_puzzle.stages |= 1u << i;
    if (psx_mod_read_byte(m + 0x48) == 1) s_puzzle.active = 1;
    if (s_puzzle.active) s_puzzle.stages |= 1;
    if (s_puzzle.stages & 2) s_puzzle.stages |= 1;
    for (unsigned i = 0; i < 3; ++i)
        if (s_puzzle.stages & (1u << i)) psx_mod_write_byte(W_IDOL_FLAGS + i, 1);
    /* +0x49 retires the previous NPC. Only the native hand-off should
     * set it, after the player has had a chance to finish the dialogue. */
    if ((s_puzzle.stages & 1) && !(s_puzzle.stages & 2)) {
        idol_unlock(cpu, W_FOREMAN);
    }
    if (s_puzzle.stages & 2) {
        if (!(s_puzzle.stages & 4)) idol_unlock(cpu, 269);
    } else if (s_puzzle.active && psx_mod_read_byte(m + 0x49) != 99) {
        psx_mod_write_byte(m + 0x48, 1);
        if (rd16(ai + 0xE) == 2) idol_check_mouth(cpu);
        const uint32_t npc = psx_mod_read_word(g_base + W_FOREMAN * W_MOBY);
        if (in_ram(npc) && psx_mod_read_byte(npc) == 4) psx_mod_write_byte(npc + 2, 2);
    }

    /* Rebuild the school's transient reservation from live swimmers.
     * Bit zero alone must not block a new jump after the last fish returns. */
    if (s_puzzle.jump_slot) {
        const uint32_t held = psx_mod_read_word(s_puzzle.jump_slot);
        uint32_t owner = 0;
        unsigned waiting = 0;
        int busy = 0;
        for (int i = 0; i < g_count; ++i) {
            uint32_t f = g_base + (unsigned)i * W_MOBY;
            if (moby_type(f) != W_IDOL_FISH) continue;
            unsigned phase = psx_mod_read_byte(f + 0x48);
            if (!idol_flight(phase)) s_puzzle.launched[i] = 0;
            if (phase == 4) idol_recover_jump(f);
            if (phase == 2) {
                ++waiting;
                if (!owner || (held & ~1u) == f) owner = f | 1u;
            }
            if (phase >= 3 && phase <= 8) busy = 1;
        }
        /* Each phase-2 fish checks the previous owner's pointer at
         * 0x80080C38, then writes its own at 0x80080F18. Two contenders
         * can keep each other waiting until the 1200-tick timeout.
         * Keep the current reservation and take the native timeout path
         * for duplicate waiters only. Never interrupt a running route. */
        if (!busy && waiting > 1) {
            for (int i = 0; i < g_count; ++i) {
                const uint32_t f = g_base + (unsigned)i * W_MOBY;
                if ((f | 1u) == owner || moby_type(f) != W_IDOL_FISH ||
                    psx_mod_read_byte(f + 0x48) != 2) continue;
                const uint32_t p = psx_mod_read_word(f);
                if (!in_ram(p) || (p & 3) || !in_ram(p + W_FISH_AI - 1) ||
                    psx_mod_read_word(p + 0x10) != s_puzzle.jump_slot) continue;
                if (getenv("SPYRO_MP_IDOL_LOG"))
                    g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol fish duplicate=%d timer=%u owner=%08x",
                                  i, rd16(p + 0x2C), owner);
                wr16(p + 0x2C, 0);
                psx_mod_write_byte(f + 0x48, 1);
            }
        }
        if (!busy && held != owner) {
            psx_mod_write_word(s_puzzle.jump_slot, owner);
            if (getenv("SPYRO_MP_IDOL_LOG"))
                g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol fish turn %08x -> %08x", held, owner);
        }
    }
    if (g_frame % 5) return;
    uint8_t msg[IDOL_BYTES] = {'I','S', (uint8_t)s_puzzle.stages,
                               (uint8_t)(s_puzzle.active | (s_puzzle.gates << 1))};
    memcpy(msg + 4, &g_frame, 4);
    if (idol_recent(s_puzzle.hit_tick, 35)) {
        memcpy(msg + 8, &s_puzzle.hit_tick, 4);
        memcpy(msg + 12, &s_puzzle.hit_index, 2);
    }
    for (int i = 0; i < 6; ++i) msg[14+i] = (uint8_t)rd16(ai + 2*i);
    msg[20] = psx_mod_read_byte(m + 0x49);
    msg[21] = (uint8_t)rd16(ai + 0x0C);
    msg[22] = (uint8_t)rd16(ai + 0x12);
    msg[23] = (uint8_t)s_puzzle.last_owner;
    if (getenv("SPYRO_MP_IDOL_LOG") && !(g_frame % 120))
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol slot=%d leader=%u stages=%u active=%u mouth=%u score=%u penalty=%u",
            slot, s_puzzle.leader, msg[2], msg[3], rd16(ai + 14),
            msg[14]+msg[15]+msg[16]+msg[17], msg[18]+msg[19]);
    spyro_mp_net_send_msg(msg, sizeof msg);
}

int spyro_mp_world_gate_started(uint32_t id) {
    return g_base && g_level == W_IDOL && id < 5 && (s_puzzle.gates & (1u << id)) &&
           psx_mod_read_word(W_LEVEL_ADDR) == W_IDOL;
}

static void idol_load(void) {
    s_local_finish = s_dancers = 0;
    memset(s_remote_break, 0, sizeof s_remote_break);
    memset(&s_puzzle, 0, sizeof s_puzzle);
}

/* The first fish's allocation also contains the entire school's
 * jump reservation and route. Neither belongs to that fish. */
/* Fish 277 is the final fixed allocation. Its jump velocity and
 * waypoint must travel with phase 4 even without a following AI. */
static uint32_t idol_ai_len(int i, uint32_t m, uint32_t type, uint32_t len) {
    const uint32_t ai = psx_mod_read_word(m);
    if (type == W_IDOL_FISH && in_ram(ai) && !(ai & 3) && in_ram(ai + W_FISH_AI - 1) &&
        (len >= W_FISH_AI || (!len && i == g_count - 1 &&
         psx_mod_read_word(ai + 0x28) == W_MOUTH &&
         psx_mod_read_word(ai + 0x10) == s_puzzle.jump_slot && s_puzzle.jump_slot))) return W_FISH_AI;
    return len;
}

static void idol_scan_actor(int i, uint32_t m, uint32_t ai, uint32_t type, uint32_t len) {
    (void)m;
    if (type == W_IDOL_FISH && len == W_FISH_AI && psx_mod_read_word(ai + 0x10) == ai + W_FISH_AI &&
        psx_mod_read_word(ai + 4) == ai + W_FISH_AI + 4)
        s_puzzle.jump_slot = ai + W_FISH_AI;
    /* The six dancers drive the shared counters. The controller and
     * its reward NPC must run the final camera and talk queue locally.
     * Streaming either can skip the hand-off or consume the forced talk. */
    if (type == 0x122 && len >= 0x24) mark_local_links(i, ai, 0x20, 0x20);
}

/* A foreman's dialogue, visibility and camera belong to the local
 * script. The room shares the prerequisites, never the NPC image. */
static int idol_local(int i, uint32_t type) {
    return (type == 0x124 && i >= 267 && i <= 269) || (type == 0x404 && i == W_MOUTH) ||
           (type == 0x1E5 && (s_puzzle.stages & 1));
}

static int idol_local_anim(uint32_t id) { return id < 5 || id == 8; }

static void idol_sample(const Tick* t) {
    idol_contacts();
    unsigned leader = (unsigned)t->me->slot;
    for (int i = 0; i < t->n_peers; ++i)
        if (t->peers[i].cur.level == g_level && t->peers[i].slot < leader) leader = t->peers[i].slot;
    if (leader != s_puzzle.leader) s_puzzle.last_sync = 0;
    s_puzzle.leader = leader;
    s_puzzle.school = idol_school(t->me, t->others, t->n_others);
}

static int idol_on_receive(const Packet* p) {
    if (!p->tick || p->len != IDOL_BYTES || p->msg[0] != 'I' || p->msg[1] != 'S') return 0;
    idol_receive(p->msg, p->from, p->tick->me->slot);
    return 1;
}

static void idol_late_tick(const Tick* t) { idol_sync(t->cpu, t->me->slot); }

static unsigned idol_send_rule(int i, uint32_t m, uint32_t type, int slot) {
    if (type != W_IDOL_FISH) return 0;
    return idol_send_fish((unsigned)i, psx_mod_read_byte(m + 0x48), slot) ? SEND_UNOWNED : SEND_NEVER;
}

static int idol_refuse(const Snapshot* s) { return s->type == W_IDOL_FISH && (s->gone || s->ai_len != W_FISH_AI); }

static int idol_accept(const Snapshot* s, const Tick* t) {
    if (s->type != W_IDOL_FISH) return ACCEPT_BY_OWNER;
    return idol_accept_fish((unsigned)s->index, s->moby, s->src[0x48], s->from, t->me->slot) ? ACCEPT_YES : ACCEPT_NO;
}

/* A switch from idle delivered by the network is not a local hit,
 * even if we are supercharging beside the player who hit it. */
static void idol_applying(const Snapshot* s) {
    if (!psx_mod_read_byte(s->moby + 0x48) && s->src[0x48]) s_remote_break[s->index] = 1;
}

static int idol_moby_word(const Snapshot* s, uint32_t off, uint32_t* word) {
    if (s->type == W_IDOL_FISH && off == 0x18) *word &= ~0x10000u;
    return 1;
}

static int idol_ai_word(const Snapshot* s, int off, uint32_t* word) {
    if (s->type != W_IDOL_FISH) return 1;
    /* Keep local path pointers, controller index and sound handle. */
    if (off == 4 || off == 0x10 || off == 0x28) return 0;
    if (off == 0x2C) *word = (*word & 0xFFFFu) | (psx_mod_read_word(s->ai_to + (uint32_t)off) & 0xFFFF0000u);
    return 1;
}

/* At the controller's distance check, all six dancer states are available.
 * Count each once, even when a remote snapshot replays a regeneration. */
static int idol_controller(CPUState* cpu) {
    if (cpu->ra != 0x8007E2B8u || !g_base || psx_mod_read_word(W_LEVEL_ADDR) != W_IDOL || !in_ram(cpu->s1)) return 0;
    unsigned mask = 0, broken = 0, settled = 0, found = 0;
    int local = 0;
    for (int i = 0; i < g_setup && found < 6; ++i) {
        const uint32_t m = g_base + W_MOBY * (uint32_t)i;
        if (moby_type(m) != 0x121) continue;
        const uint32_t ai = psx_mod_read_word(m);
        if (!in_ram(ai) || psx_mod_read_word(ai + 4) != (cpu->s3 - g_base) / W_MOBY) continue;
        const unsigned bit = 1u << found++;
        const unsigned phase = psx_mod_read_byte(m + 0x48);
        const unsigned idol = psx_mod_read_word(ai);
        if (phase != 1 && phase != 2 && phase != 5) {
            if (!phase && idol < (unsigned)g_setup &&
                !psx_mod_read_byte(g_base + W_MOBY * idol + 0x48))
                s_remote_break[i] = s_remote_break[idol] = 0;
            continue;
        }
        ++broken;
        settled += phase == 5;
        mask |= bit;
        if (!(s_dancers & bit) && idol < (unsigned)g_setup) {
            const uint32_t target = g_base + W_MOBY * idol;
            const Player me = { rd(W_SPYRO_ADDR), rd(W_SPYRO_ADDR + 4), rd(W_SPYRO_ADDR + 8), 0 };
            local |= (rd(W_SPYRO_ADDR + 0x58) == 9 || rd(W_SPYRO_ADDR + 0x50) == 0x3D) &&
                dist2(&me, rd(target + 12), rd(target + 16), rd(target + 20)) < 0x1000 * 0x1000 &&
                !s_remote_break[idol] && !s_remote_break[i];
        }
    }
    const unsigned state = psx_mod_read_byte(cpu->s3 + 0x48);
    if (found == 6 && (state < 4 || state == 9)) {
        if (mask != s_dancers) s_local_finish = broken == 6 && local;
        const uint32_t before = psx_mod_read_word(cpu->s1 + 4);
        const uint32_t counts = broken | (settled << 16);
        if (before != counts) psx_mod_write_word(cpu->s1 + 4, counts);
        if (getenv("SPYRO_MP_IDOL_LOG") && (mask != s_dancers || before != counts))
            g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol mask=%02x counters=%08x -> %08x local=%d",
                          mask, before, counts, s_local_finish);
        s_dancers = mask;
    }
    return 0;
}

static int idol_camera(CPUState* cpu) {
    if (cpu->ra != 0x8007E390u || !g_base || s_local_finish) return 0;
    if (getenv("SPYRO_MP_IDOL_LOG")) g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol spectator camera skipped");
    return 1;
}

static int idol_sequence_camera(CPUState* cpu) {
    return g_base && (cpu->ra == 0x8007F908u || cpu->ra == 0x8007FACCu) && !idol_recent(s_puzzle.sequence, 900);
}

static int idol_on_relocation(CPUState* cpu) {
    if (!g_base || g_level != W_IDOL) return 0;
    const int allow = idol_relocation(cpu);
    if (getenv("SPYRO_MP_IDOL_LOG"))
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol relocation ra=%08x allow=%d", cpu->ra, allow);
    return !allow;
}

static int idol_allow_dialog(uint32_t moby, int i) {
    if (moby_type(moby) == 0x232 && getenv("SPYRO_MP_IDOL_LOG"))
        g_mp_api->log(g_self, OP_MOD_LOG_INFO, "idol reward dialogue npc=%d local=%d finisher=%d remote_tick=%u",
                      i, g_local_actor[i], s_local_finish, g_applied_at[i]);
    if (s_puzzle.reward_npc == moby && idol_recent(s_puzzle.reward_tick, 60)) {
        s_puzzle.reward_npc = 0;
        return 1;
    }
    if (moby_type(moby) != 0x124) return 0;
    const uint32_t ai = psx_mod_read_word(moby);
    if (!in_ram(ai) || psx_mod_read_byte(ai) != 4) return 0;
    s_puzzle.fish_dialog = moby;
    return 1;
}

const LevelModule idol_level = {
    .id = W_IDOL,
    .load = idol_load,
    .ai_len = idol_ai_len,
    .scan_actor = idol_scan_actor,
    .sample = idol_sample,
    .receive = idol_on_receive,
    .late_tick = idol_late_tick,
    .local_actor = idol_local,
    .local_anim = idol_local_anim,
    .send_rule = idol_send_rule,
    .refuse = idol_refuse,
    .accept = idol_accept,
    .applying = idol_applying,
    .moby_word = idol_moby_word,
    .ai_word = idol_ai_word,
    .on_distance = idol_controller,
    .on_camera = idol_camera,
    .on_sequence_camera = idol_sequence_camera,
    .on_action = idol_action,
    .on_relocation = idol_on_relocation,
    .allow_dialog = idol_allow_dialog,
};
