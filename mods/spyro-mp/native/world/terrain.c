/* Spyro 2 multiplayer - terrain animations.
 *
 * Gates, bridges and fences that open are terrain
 * animations: 0x8002365C(id, and, or) changes the flags of every entry of
 * animation id (byte 1; the lists at 0x800681D4, 7 x {count, pointer to
 * count entry pointers}, entry byte 0 = id), and (id, 0xFC, 0) starts one.
 * Only the game of the player who triggered it calls it: Hurricos' fences
 * vanished for everyone (their moby is synced) but stayed solid for the
 * others. So each call from gameplay that changes the flags is sent as
 *   u8 'A', u8 id, u16 level, u32 moby array address, u8 and, u8 or, u16 serial
 * (repeated like 'H') and the receivers make the same call. Calls during
 * the first W_ANIM_QUIET ticks of a level are the level's own set-up, done
 * by every player, and are not sent. */
#include "level.h"

int g_anim_remote;          /* our own call for a received 'A' */
unsigned g_anim_sent, g_anim_recv;

static int local_terrain_anim(uint32_t id) { return g_here->local_anim && g_here->local_anim(id); }

void spyro_mp_world_anim_changed(uint32_t id, uint32_t and_mask, uint32_t or_bits) {
    if (!g_anim_remote && and_mask == 0xFC && g_here->anim_started) g_here->anim_started(id);
    if (g_anim_remote || !g_base || spyro_mp_net_my_slot() < 0 || psx_mod_read_word(W_STATE_ADDR) != 0 ||
        psx_mod_read_word(W_LEVEL_TICK) < W_ANIM_QUIET)
        return;
    if (speedway_level(g_level) || local_terrain_anim(id)) return;
    uint8_t m[10] = { 'A', (uint8_t)id };
    memcpy(m + 2, &g_level, 2);
    memcpy(m + 4, &g_base, 4);
    m[8] = (uint8_t)and_mask;
    m[9] = (uint8_t)or_bits;
    queue_rel(m);
    ++g_anim_sent;
}

uint32_t spyro_mp_world_anim_flags(uint32_t id) {
    uint32_t h = 0;
    for (uint32_t l = 0; l < 7; ++l) {
        const uint32_t count = psx_mod_read_word(W_ANIM_LISTS + 8u * l), list = psx_mod_read_word(W_ANIM_LISTS + 8u * l + 4u);
        if (!in_ram(list) || count > 512) continue;
        for (uint32_t k = 0; k < count; ++k) {
            const uint32_t e = psx_mod_read_word(list + 4u * k);
            if (in_ram(e) && psx_mod_read_byte(e) == (id & 0xFFu)) h = h * 31u + psx_mod_read_byte(e + 1) + 1u;
        }
    }
    return h;
}

void run_anim(const uint8_t* msg) {
    if (!g_cpu) return;
    CPUState* c = g_cpu;
    const uint32_t a0 = c->a0, a1 = c->a1, a2 = c->a2, a3 = c->a3, v0 = c->v0, v1 = c->v1;
    c->a0 = msg[1];
    c->a1 = msg[8];
    c->a2 = msg[9];
    g_anim_remote = 1;
    g_mp_api->call(c, W_ANIM_FN);
    g_anim_remote = 0;
    c->a0 = a0; c->a1 = a1; c->a2 = a2; c->a3 = a3; c->v0 = v0; c->v1 = v1;
    ++g_anim_recv;
}

/* A distant plate may not run its AI at all. Restore the stopped open
 * frame on every track once, without replaying an already open door. */
void resume_door_tracks(uint32_t id, unsigned open) {
    /* Setting the cursor and stopping skips the native collision update.
     * Resume each closed track independently. An open track would close
     * again if restarted along with the others. */
    for (unsigned l = 2; l <= 6; l += 2) {
        const uint32_t table = W_ANIM_LISTS + 8u * l;
        const uint32_t count = psx_mod_read_word(table), list = psx_mod_read_word(table + 4);
        if (!count || count > 512 || !in_ram(list) || !in_ram(list + 4u * count - 1u)) continue;
        for (unsigned k = 0; k < count; ++k) {
            const uint32_t e = psx_mod_read_word(list + 4u * k);
            if (!in_ram(e) || !in_ram(e + 3) || psx_mod_read_byte(e) != id) continue;
            const uint8_t flags = psx_mod_read_byte(e + 1);
            const unsigned frame = psx_mod_read_byte(e + 2);
            if (!(flags & 2u) || frame == open) continue;
            psx_mod_write_byte(e + 1, (uint8_t)(flags & 0xFCu));
            if (test_mode_log()) {
                char line[112];
                snprintf(line, sizeof line, "level=%u door=%u list=%u resume=%u target=%u", g_level, id, l, frame, open);
                test_log_line(line);
            }
        }
    }
}

void anim_receive(const uint8_t* msg, int from) {
    uint16_t serial;
    memcpy(&serial, msg + 10, 2);
    if (!same_level(msg) || local_terrain_anim(msg[1]) || dyn_seen(from, serial)) return;
    run_anim(msg);
}
